/**
* File: micDataProcessor.cpp
*
* Author: Lee Crippen
* Created: 9/27/2017
*
* Description: Handles processing the mic samples from the robot process: combining the channels,
*              and extracting direction data.
*
* Copyright: Anki, Inc. 2017
*
*/


// Signal Essence Includes
#include "mmif.h"
#include "policy_actions.h"
#include "se_diag.h"

#include "cozmoAnim/animContext.h"
#include "cozmoAnim/animProcessMessages.h"
#include "cozmoAnim/beatDetector/beatDetector.h"
#include "cozmoAnim/faceDisplay/faceDisplay.h"
#include "cozmoAnim/micData/micDataProcessor.h"
#include "cozmoAnim/micData/micDataSystem.h"
#include "cozmoAnim/micData/micDataInfo.h"
#include "cozmoAnim/micData/micImmediateDirection.h"
#include "cozmoAnim/showAudioStreamStateManager.h"
#include "cozmoAnim/speechRecognizer/speechRecognizerSystem.h"
#include "audioUtil/speechRecognizer.h"
#include "util/console/consoleInterface.h"
#include "util/console/consoleFunction.h"
#include "util/cpuProfiler/cpuProfiler.h"
#include "util/fileUtils/fileUtils.h"
#include "util/helpers/ankiDefines.h"
#include "util/logging/logging.h"
#include "util/math/math.h"
#include "util/threading/threadPriority.h"
#include "clad/robotInterface/messageRobotToEngine_sendAnimToEngine_helper.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <list>
#include <sched.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <cstring>


namespace Anki {
namespace Vector {
namespace MicData {

namespace {
  
#define LOG_CHANNEL "Microphones"

// WireOS Control: when /run/wired/listen_mic exists, tap mic PCM to
// /run/wired/mic.sock for wired → browser speaker.
// Flag contents:
//   "mono" / "1" / empty → processed SE mono (Nghe robot)
//   "0"|"1"|"2"|"3"      → raw planar channel N only (mic test), +DC/gain
void MaybeSendWiredListenMic(const AudioUtil::AudioSample* mono,
                             const AudioUtil::AudioSample* rawPlanar,
                             uint32_t nSamples)
{
  static int fd = -1;
  static bool haveAddr = false;
  static sockaddr_un addr{};
  static int cachedChannel = -1; // -1 = mono
  static uint32_t refreshCounter = 0;
  static AudioUtil::AudioSample chBuf[kSamplesPerBlockPerChannel];
  static int bias = 0;
  static int biasChannel = -2;

  if (nSamples == 0 || nSamples > kSamplesPerBlockPerChannel) {
    return;
  }
  if (access("/run/wired/listen_mic", F_OK) != 0) {
    if (fd >= 0) {
      close(fd);
      fd = -1;
    }
    cachedChannel = -1;
    biasChannel = -2;
    return;
  }

  // Re-read channel selection every chunk (tiny file) so test never sticks on mono.
  ++refreshCounter;
  {
    int ch = -1;
    const int rfd = open("/run/wired/listen_mic", O_RDONLY | O_CLOEXEC);
    if (rfd >= 0) {
      char buf[16] = {};
      const ssize_t n = read(rfd, buf, sizeof(buf) - 1);
      close(rfd);
      if (n > 0) {
        // First non-space char: digit 0-3 → channel, else mono.
        for (ssize_t i = 0; i < n; ++i) {
          const char c = buf[i];
          if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            continue;
          }
          if (c >= '0' && c <= '3') {
            ch = c - '0';
          }
          break;
        }
      }
    }
    if (ch != cachedChannel) {
      cachedChannel = ch;
      biasChannel = -2; // reset DC tracker on channel change
    }
  }

  if (fd < 0) {
    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
      return;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
      fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
  }
  if (!haveAddr) {
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, "/run/wired/mic.sock", sizeof(addr.sun_path) - 1);
    haveAddr = true;
  }

  const AudioUtil::AudioSample* out = mono;
  if (cachedChannel >= 0 && cachedChannel < static_cast<int>(kNumInputChannels) && rawPlanar != nullptr) {
    // Planar layout from body: [ch0 x N][ch1 x N][ch2 x N][ch3 x N]
    const AudioUtil::AudioSample* src = rawPlanar + (cachedChannel * nSamples);
    if (biasChannel != cachedChannel) {
      bias = static_cast<int>(src[0]) << 10;
      biasChannel = cachedChannel;
    }
    constexpr int iirCoefPower = 10;
    constexpr int iirMult = 1023;
    for (uint32_t i = 0; i < nSamples; ++i) {
      bias = ((bias * iirMult) >> iirCoefPower) + src[i];
      int s = src[i] - (bias >> iirCoefPower);
      s <<= 3; // gain x8 — same as NoProcessingSingleMic
      if (s > 32767) s = 32767;
      if (s < -32768) s = -32768;
      chBuf[i] = static_cast<AudioUtil::AudioSample>(s);
    }
    out = chBuf;

    // Live proof file: RMS of all 4 raw channels + selected. Polled by :8080 Test micro.
    // Format: sel=N rms0=.. rms1=.. rms2=.. rms3=.. play=..
    if ((refreshCounter % 10) == 0) {
      uint64_t sumSq[kNumInputChannels] = {};
      for (uint32_t ch = 0; ch < kNumInputChannels; ++ch) {
        const AudioUtil::AudioSample* p = rawPlanar + (ch * nSamples);
        for (uint32_t i = 0; i < nSamples; ++i) {
          const int32_t v = p[i];
          sumSq[ch] += static_cast<uint64_t>(v * v);
        }
      }
      uint64_t playSq = 0;
      for (uint32_t i = 0; i < nSamples; ++i) {
        const int32_t v = chBuf[i];
        playSq += static_cast<uint64_t>(v * v);
      }
      char line[160];
      const int n = snprintf(
          line, sizeof(line),
          "sel=%d rms0=%u rms1=%u rms2=%u rms3=%u play=%u\n",
          cachedChannel,
          static_cast<unsigned>(sumSq[0] / nSamples),
          static_cast<unsigned>(sumSq[1] / nSamples),
          static_cast<unsigned>(sumSq[2] / nSamples),
          static_cast<unsigned>(sumSq[3] / nSamples),
          static_cast<unsigned>(playSq / nSamples));
      if (n > 0) {
        const int wfd = open("/run/wired/mic_ch_rms",
                             O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (wfd >= 0) {
          (void)write(wfd, line, static_cast<size_t>(n));
          close(wfd);
        }
      }
    }
  } else if (mono == nullptr) {
    return;
  }

  const ssize_t bytes = static_cast<ssize_t>(nSamples * sizeof(AudioUtil::AudioSample));
  (void)sendto(fd, out, static_cast<size_t>(bytes), MSG_DONTWAIT,
               reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
}
#define CONSOLE_GROUP "MicData"

  CONSOLE_VAR(bool, kMicData_SpeakerNoiseDisablesMics, CONSOLE_GROUP, false);

  // Time necessary for the VAD logic to wait when there's no activity, before we begin skipping processing for
  // performance. Note that this probably needs to at least be as long as the trigger, which is ~ 500-750ms.
  CONSOLE_VAR_RANGED(uint32_t, kMicData_QuietTimeCooldown_ms, CONSOLE_GROUP, 1000, 500, 10000);

#if ANKI_DEV_CHEATS
  // SaveRawFullIntent / CollectRawTriggers removed — WireOS never writes micdata WAVs.
  
  CONSOLE_VAR(bool, kMicData_ForceEnableMicDataProc, CONSOLE_GROUP, false);
  CONSOLE_VAR(bool, kMicData_ForceDisableMicDataProc, CONSOLE_GROUP, false);
  
  uint8_t _currentDevForcedProcesState = 0;
  CONSOLE_VAR_ENUM(uint8_t, kDevForceProcessState, CONSOLE_GROUP, _currentDevForcedProcesState,
                   "NormalOperation,None,NoProcessingSingleMic,SigEsBeamformingOff,SigEsBeamformingOn");
  
  std::list<Anki::Util::IConsoleFunction> sConsoleFuncs;

#endif // ANKI_DEV_CHEATS

  CONSOLE_VAR(bool, kBeatDetectorUseProcessedAudio, CONSOLE_GROUP, true);
  
  #define ENABLE_MIC_PROCESSING_STATE_UPDATE_LOG 0
  using MicProcessingState = MicDataProcessor::ProcessingState;
  const MicProcessingState kDefaultProcessingState = MicProcessingState::SigEsBeamformingOff;
  const MicProcessingState kLowPowerModeProcessingState = MicProcessingState::NoProcessingSingleMic;

} // anonymous namespace

CONSOLE_VAR_RANGED(float, maxProcessingTimePerDrop_ms,      "CpuProfiler", 5, 5, 32);

#if ANKI_CPU_PROFILER_ENABLED
CONSOLE_VAR_RANGED(float, maxTriggerProcTime_ms,            ANKI_CPU_CONSOLEVARGROUP, 10, 10, 32);
CONSOLE_VAR_ENUM(u8,      kMicDataProcessorRaw_Logging,     ANKI_CPU_CONSOLEVARGROUP, 0, Util::CpuProfiler::CpuProfilerLogging());
CONSOLE_VAR_ENUM(u8,      kMicDataProcessorTrigger_Logging, ANKI_CPU_CONSOLEVARGROUP, 0, Util::CpuProfiler::CpuProfilerLogging());
#endif

constexpr auto kCladMicDataTypeSize = sizeof(RobotInterface::MicData::data)/sizeof(RobotInterface::MicData::data[0]);
static_assert(kCladMicDataTypeSize == kIncomingAudioChunkSize,
              "Expecting size of MicData::data to match kIncomingAudioChunkSize");



void MicDataProcessor::SetupConsoleFuncs()
{
#if ANKI_DEV_CHEATS
  // TODO: Left method for furture console vars
#endif
}
# undef CONSOLE_GROUP


MicDataProcessor::MicDataProcessor(const Anim::AnimContext* context, MicDataSystem* micDataSystem,
                                   const std::string& writeLocation)
: _context(context)
, _micDataSystem(micDataSystem)
, _writeLocationDir(writeLocation)
, _micImmediateDirection(std::make_unique<MicImmediateDirection>())
, _beatDetector(std::make_unique<BeatDetector>())
{
  // Init the various SE processing
  MMIfInit(0, nullptr);
  InitVAD();

  // Cache off the indices of the SE processing variables we will be accessing
  _bestSearchBeamIndex = SEDiagGetIndex("fdsearch_best_beam_index");
  _bestSearchBeamConfidence = SEDiagGetIndex("fdsearch_best_beam_confidence");
  _selectedSearchBeamIndex = SEDiagGetIndex("search_result_best_beam_index");
  _selectedSearchBeamConfidence = SEDiagGetIndex("search_result_best_beam_confidence");
  _searchConfidenceState = SEDiagGetIndex("fdsearch_confidence_state");
  _policyFallbackFlag = SEDiagGetIndex("policy_fallback_flag");
  
  SetupConsoleFuncs();
}

void MicDataProcessor::Init()
{
  ASSERT_NAMED(_micDataSystem != nullptr, "MicDataProcessor.Init._micDataSystem.IsNull");
  ASSERT_NAMED(_micDataSystem->GetSpeechRecognizerSystem() != nullptr,
               "MicDataProcessor.Init._micDataSystem.GetSpeechRecognizerSystem.IsNull");
  // Link recognizer
  _speechRecognizerSystem = _micDataSystem->GetSpeechRecognizerSystem();
  
  // Set initial processing state
  SetActiveMicDataProcessingState(kDefaultProcessingState);
  
  // Start the thread doing the SE processing of audio
  _processThread = std::thread(&MicDataProcessor::ProcessRawLoop, this);
  
  // Start the thread doing the Sensory processing of audio
  _processTriggerThread = std::thread(&MicDataProcessor::ProcessTriggerLoop, this);
}

void MicDataProcessor::InitVAD()
{
  _sVadConfig.reset(new SVadConfig_t());
  _sVadObject.reset(new SVadObject_t());

  /* set up VAD */
  SVadSetDefaultConfig(_sVadConfig.get(), kSamplesPerBlockPerChannel, (float)AudioUtil::kSampleRate_hz);
  _sVadConfig->AbsThreshold = 250.0f; // was 400
  _sVadConfig->HangoverCountDownStart = 10;  // was 25, make 25 blocks (1/4 second) to see it actually end a couple times
  SVadInit(_sVadObject.get(), _sVadConfig.get());
}

void MicDataProcessor::VoiceTriggerWordDetection(const AudioUtil::SpeechRecognizerCallbackInfo& info)
{
  TriggerWordDetectCallback(TriggerWordDetectSource::Voice, info);
}
  
void MicDataProcessor::FakeTriggerWordDetection(bool fromMute)
{
  const AudioUtil::SpeechRecognizerCallbackInfo info {
    .result       = "",
    .startTime_ms = 0,
    .endTime_ms   = 0,
    .score        = 0.0f
  };
  const auto source = fromMute ? TriggerWordDetectSource::ButtonFromMute : TriggerWordDetectSource::Button;
  TriggerWordDetectCallback(source, info);
}

void MicDataProcessor::GetLatestMicDirectionData(MicDirectionData& out_lastSample,
                                                 DirectionIndex& out_dominantDirection) const
{
  out_lastSample = _micImmediateDirection->GetLatestSample();
  out_dominantDirection = _micImmediateDirection->GetDominantDirection();
}
  
void MicDataProcessor::StartOpenMic()
{
  if (_micDataSystem->IsMicMuted()) {
    return;
  }
  static std::atomic<bool> sPending{false};
  if (sPending.exchange(true)) {
    return;
  }

  // After detect/TTS, Xiaozhi often keeps the Vector stream (noaudio). A second
  // ArmOpenMic used to bail on HasStreamingJob → ting/cyan with no new Hotword,
  // so the backpack blinked forever and cloud never ListenStart'd.
  if (_micDataSystem->HasStreamingJob()) {
    LOG_INFO("MicDataProcessor.OpenMic", "Replacing leftover stream before reopen");
    _micDataSystem->ClearStreamingJobForRelisten();
  }

  // Same stream arm as continuous FakeTrigger (official listen + CreateStreamJob).
  // Only the earcon/get-in differs: WithoutGetIn (ting, keep walking) and no
  // TriggerWordDetected to engine (that would freeze in BehaviorReactToVoiceCommand).
  _micDataSystem->SetWillStream(true);
  _micDataSystem->SetOfficialListen(true);
  auto openJob = [this](bool success) {
    sPending.store(false);
    if (!success) {
      _micDataSystem->SetWillStream(false);
      _micDataSystem->SetOfficialListen(false);
      LOG_WARNING("MicDataProcessor.OpenMic", "Ting response failed — mic not opened");
      return;
    }
    if (_micDataSystem->HasStreamingJob()) {
      LOG_INFO("MicDataProcessor.OpenMic", "Replacing stream that appeared during ting");
      _micDataSystem->ClearStreamingJobForRelisten();
    }
    _micDataSystem->MarkOpenMicStream();
    // Same CreateStreamJob path as continuous FakeTrigger (Processed SE audio).
    // Continuous uses kTriggerOverlapSize_ms (50) because the trigger-word buffer
    // already holds speech; after ting there is no prior speech in that buffer,
    // so keep 400ms pre-roll or the first syllables are cut (STT "vấp").
    CreateStreamJob(CloudMic::StreamType::Normal, 400);
    LOG_INFO("MicDataProcessor.OpenMic",
             "Mic open after ting — same CreateStreamJob as continuous, 400ms pre-roll, no standing listen");
  };

  ShowAudioStreamStateManager* show = _context->GetShowAudioStreamStateManager();
  if (show != nullptr && show->HasValidTriggerResponse()) {
    show->SetPendingTriggerResponseWithoutGetIn(openJob);
    LOG_INFO("MicDataProcessor.OpenMic", "Ting armed, backpack cyan, no engine listen");
    return;
  }
  LOG_INFO("MicDataProcessor.OpenMic", "No ting available — opening the mic anyway");
  openJob(true);
}

void MicDataProcessor::TriggerWordDetectCallback(TriggerWordDetectSource source,
                                                 const AudioUtil::SpeechRecognizerCallbackInfo& info)
{
  // Open mode: chime and cyan only. triggerWordDetected would freeze Vector
  // in BehaviorReactToVoiceCommand.
  if (access(kXiaozhiOpenMicModePath, F_OK) == 0) {
    // Already uplinking: ignore Hey Vector / false wake. Calling StartOpenMic
    // here re-tings, clears the stream, and cuts the utterance mid-speech
    // (cloud then sees partial STT like "bài hát").
    if (_micDataSystem->HasStreamingJob()) {
      LOG_INFO("MicDataProcessor.OpenMic", "Ignore wake — mic already open");
      return;
    }
    StartOpenMic();
    return;
  }

  ShowAudioStreamStateManager* showStreamState = _context->GetShowAudioStreamStateManager();
  // No wake response is set up: leave an ambient stream alone.
  if (!showStreamState->HasValidTriggerResponse())
  {
    return;
  }
  // Ignore extra triggers during a real listen. An ambient (walking) stream
  // is stopped so Hey Vector can enter the standing listen once.
  if (_micDataSystem->HasStreamingJob() && !_micDataSystem->ReleaseAmbientStreamForWake())
  {
    return;
  }
  _micDataSystem->SetOfficialListen(true);
  
  // By the time the earcon completes, engine may have changed its response, so assume the decision to stream
  // should be based on the engine-requested state at the time of the trigger word callback. Ugh.
  // Anyway, we should cache shouldStream and use it in earConCallback
  bool shouldStream = showStreamState->ShouldStreamAfterTriggerWordResponse();
  
  // Start command stream after EarCon completes
  auto earConCallback = [this,shouldStream](bool success) {
    // If we didn't succeed, it means that we didn't have a wake word response setup
    if (success) {
      RobotTimeStamp_t mostRecentTimestamp = CreateTriggerWordDetectedJobs(shouldStream);
      LOG_INFO("MicDataProcessor.TWCallback", "Timestamp %d", (TimeStamp_t)mostRecentTimestamp);
    }
    else {
      // since we're not opening up a stream, we need to reset the streaming light since it get's turned on
      // when we hear the trigger word
      _micDataSystem->SetWillStream(false);
      _micDataSystem->SetOfficialListen(false);
      LOG_WARNING("MicDataProcessor.TWCallback", "Don't have a wake word response setup");
    }
  };
  
  const bool muteButton = (source == TriggerWordDetectSource::ButtonFromMute);
  const bool buttonPress = (source == TriggerWordDetectSource::Button) || muteButton;
  if( muteButton ) {
    // don't play the get-in if this trigger word started from mute, because the mute animation should be playing
    showStreamState->SetPendingTriggerResponseWithoutGetIn(earConCallback);
  } else {
    showStreamState->SetPendingTriggerResponseWithGetIn(earConCallback);
  }

  const auto currentDirection = _micImmediateDirection->GetDominantDirection();
  const bool willStreamAudio = showStreamState->ShouldStreamAfterTriggerWordResponse() &&
                               !_micDataSystem->ShouldSimulateStreaming();

  // Set up a message to send out about the triggerword
  RobotInterface::TriggerWordDetected twDetectedMessage;
  twDetectedMessage.direction = currentDirection;
  twDetectedMessage.isButtonPress = buttonPress;
  twDetectedMessage.fromMute = muteButton;
  twDetectedMessage.triggerScore = (uint32_t) info.score;
  twDetectedMessage.willOpenStream = willStreamAudio;
  auto engineMessage = std::make_unique<RobotInterface::RobotToEngine>(std::move(twDetectedMessage));
  _micDataSystem->SendMessageToEngine(std::move(engineMessage));

  // Tell signal essence software to lock in on the current direction if it's known
  // NOTE: This is disabled for now as we've gotten better accuracy with the direction of the intent
  // that happens after this point, so it is currently not desireable to lock in the supposed trigger direction,
  // as that direction can be incorrect due to motor noise, speaker noise, etc.
  // The code is left here with this comment to make resurrecting this functionality in the SE software easier in the
  // future, if desired.
  // if (currentDirection != kDirectionUnknown)
  // {
  //   std::lock_guard<std::mutex> lock(_seInteractMutex);
  //   PolicySetKeyPhraseDirection(currentDirection);
  // }

  LOG_INFO("MicDataProcessor.TWCallback", "Direction index %d", currentDirection);
}
  
RobotTimeStamp_t MicDataProcessor::CreateStreamJob(CloudMic::StreamType streamType,
                                                  uint32_t overlapLength_ms)
{
  // Setup Job
  auto newJob = std::make_shared<MicDataInfo>();
  newJob->_writeLocationDir = Util::FileUtils::FullFilePath({_writeLocationDir, "triggeredCapture"});
  newJob->_writeNameBase = ""; //use autogen names
  newJob->_numMaxFiles = 100;
  newJob->_type = streamType;
  // WireOS / Xiaozhi: never persist mic captures to disk, even if ANKI_DEV_CHEATS=1.
  // Continuous FakeTrigger + WAV encode/save was ballooning vic-anim RSS (triggeredCapture /
  // triggersOnly under /data/.../cache/micdata). Still collect Processed in RAM for cloud uplink.
  newJob->EnableDataCollect(MicDataType::Processed, /*saveToFile=*/false);
  newJob->SetTimeToRecord(MicDataInfo::kMaxRecordTime_ms);
  newJob->SetAudioFadeInTime(MicDataInfo::kDefaultAudioFadeIn_ms);
  
  // Copy the current audio chunks in the trigger overlap buffer
  // The immediate buffer is bigger than just the overlap time (time right after trigger end but before trigger was
  // recognized), so that the immediate buffer also contains the trigger itself. So here we set our start index to
  // only capture that in-between time, and push it into the streaming job for intent matching
  std::lock_guard<std::mutex> lock(_procAudioXferMutex);
  DEV_ASSERT(_procAudioRawComplete >= _procAudioXferCount,
             "MicDataProcessor.CreateStreamJob.AudioProcIdx");
  
  if (overlapLength_ms > 0) {
    const auto overlapCount = overlapLength_ms / kTimePerChunk_ms;
    const auto maxIndex = _procAudioRawComplete - _procAudioXferCount;
    size_t triggerOverlapStartIdx = (maxIndex > overlapCount) ? (maxIndex - overlapCount) : 0;
    
    for (size_t i=triggerOverlapStartIdx; i<maxIndex; ++i)
    {
      const auto& audioBlock = _immediateAudioBuffer[i].audioBlock;
      newJob->CollectProcessedAudio(audioBlock.data(), audioBlock.size());
    }

    // Copy the current audio chunks in the trigger overlap buffer
    for (size_t i=0; i<_immediateAudioBuffer.size(); ++i)
    {
      const auto& audioBlock = _immediateAudioBuffer[i].audioBlock;
      newJob->CollectRawAudio(audioBlock.data(), audioBlock.size());
    }
  }

  const bool isStreamingJob = true;
  _micDataSystem->AddMicDataJob(newJob, isStreamingJob);
  
  RobotTimeStamp_t mostRecentTimestamp = _immediateAudioBuffer[_procAudioRawComplete-1].timestamp;
  return mostRecentTimestamp;
}

RobotTimeStamp_t MicDataProcessor::CreateTriggerWordDetectedJobs(bool shouldStream)
{
  RobotTimeStamp_t mostRecentTimestamp = 0;
  if (shouldStream)
  {
    // First we create the job responsible for streaming the intent after the trigger
    mostRecentTimestamp = CreateStreamJob(CloudMic::StreamType::Normal, kTriggerOverlapSize_ms);
  } else {
    LOG_INFO("MicDataProcessor.CreateTriggerWordDetectedJobs.NoStreaming", "Not adding streaming jobs because disabled");
  }

  // WireOS: never spawn the DEV_CHEATS "triggersOnly" WAV capture job (was saveTriggerOnly=true
  // whenever ANKI_DEV_CHEATS). Continuous conversation made that path run every FakeTrigger.

  return mostRecentTimestamp;
}

MicDataProcessor::~MicDataProcessor()
{
  _processThreadStop = true;
  _xferAvailableCondition.notify_all();
  _dataReadyCondition.notify_all();
  _processThread.join();
  _processTriggerThread.join();

  MMIfDestroy();
}

void MicDataProcessor::ProcessRawAudio(RobotTimeStamp_t timestamp,
                                       const AudioUtil::AudioSample* audioChunk,
                                       uint32_t robotStatus,
                                       float robotAngle)
{
  ANKI_CPU_PROFILE("MicDataProcessor::ProcessRawAudio");
  TimedMicData* nextSampleSpot = nullptr;
  {
    // Note we don't bother to free any slots here that have been consumed (by comparing size to _procAudioXferCount)
    // because it's unnecessary with the circular buffer.

    std::unique_lock<std::mutex> lock(_procAudioXferMutex);
    auto xferAvailableCheck = [this] () {
      return _processThreadStop || _procAudioXferCount < _immediateAudioBuffer.capacity();
    };
    _xferAvailableCondition.wait(lock, xferAvailableCheck);

    if (_processThreadStop) {
      return;
    }

    // Now we can be sure we have a free slot, so go ahead and grab it
    if (_immediateAudioBuffer.size() < _immediateAudioBuffer.capacity()) {
        _procAudioRawComplete = _immediateAudioBuffer.size();
    } else {
        _procAudioRawComplete = _immediateAudioBuffer.size() - 1;
    }
    nextSampleSpot = &_immediateAudioBuffer.push_back();
  }

  TimedMicData& nextSample = *nextSampleSpot;
  nextSample.timestamp = timestamp;
  MicDirectionData directionResult = ProcessMicrophonesSE(
    audioChunk,
    nextSample.audioBlock.data(),
    robotStatus,
    robotAngle);

  // WireOS: optional live tap of processed mono → wired Control "Nghe robot"
  MaybeSendWiredListenMic(nextSample.audioBlock.data(), audioChunk, kSamplesPerBlockPerChannel);

  // Feed the samples to the beat detector. Optionally either use a raw single channel (the first quarter of the
  // un-interleaved audio block) or the processed audio block
  auto* audioSource = kBeatDetectorUseProcessedAudio ? nextSample.audioBlock.data() : audioChunk;
  
  UpdateBeatDetector(audioSource, kSamplesPerBlockPerChannel);
  
  // Now we're done filling out this slot, update the count so it can be consumed
  {
    std::lock_guard<std::mutex> lock(_procAudioXferMutex);
    ++_procAudioXferCount;
    _procAudioRawComplete = _immediateAudioBuffer.size();
  }
  _dataReadyCondition.notify_all();

  // Store off this most recent result in our immedate direction tracking
  _micImmediateDirection->AddDirectionSample(directionResult);

  // Set up a message to send out about the direction
  RobotInterface::MicDirection newMessage;
  newMessage.timestamp = (TimeStamp_t)timestamp;
  newMessage.direction = directionResult.winningDirection;
  newMessage.confidence = directionResult.winningConfidence;
  newMessage.selectedDirection = directionResult.selectedDirection;
  newMessage.selectedConfidence = directionResult.selectedConfidence;
  newMessage.activeState = directionResult.activeState;
  newMessage.latestPowerValue = directionResult.latestPowerValue;
  newMessage.latestNoiseFloor = directionResult.latestNoiseFloor;
  std::copy(
    directionResult.confidenceList.begin(),
    directionResult.confidenceList.end(),
    newMessage.confidenceList);
  
  auto engineMessage = std::make_unique<RobotInterface::RobotToEngine>(std::move(newMessage));
  _micDataSystem->SendMessageToEngine(std::move(engineMessage));
}

MicDirectionData MicDataProcessor::ProcessMicrophonesSE(const AudioUtil::AudioSample* audioChunk,
                                                        AudioUtil::AudioSample* bufferOut,
                                                        uint32_t robotStatus,
                                                        float robotAngle)
{
  std::lock_guard<std::mutex> lock(_seInteractMutex);
  PolicySetAbsoluteOrientation(robotAngle);
  // Note that currently we are only monitoring the moving flag. We _could_ also discard mic data when the robot
  // is picked up, but that is being evaluated with design before implementation, see VIC-1219
  const bool robotIsMoving = static_cast<bool>(robotStatus & (uint32_t)RobotStatusFlag::IS_MOVING);
  const bool robotStoppedMoving = !robotIsMoving && _robotWasMoving;
  _isInLowPowerMode = static_cast<bool>(robotStatus & (uint32_t)RobotStatusFlag::CALM_POWER_MODE);
  _robotWasMoving = robotIsMoving;

  // Check if we are playing audio through the speaker. Add a small delay after the speaker
  // stops 'playing', since it's possible that the speaker is still actually playing stuff
  // for a small time after this starts to return false.
  const auto speakerCooldown_ms = _micDataSystem->GetSpeakerLatency_ms();
  const auto speakerCooldownLimit = speakerCooldown_ms / kTimePerChunk_ms;
  if (_micDataSystem->IsSpeakerPlayingAudio()) {
    _isSpeakerActive = true;
    _speakerCooldownCnt = speakerCooldownLimit;
  } else if (_speakerCooldownCnt-- == 0) {
    _isSpeakerActive = false;
  }
  
  const bool speakerStoppedPlaying = !_isSpeakerActive && _wasSpeakerActive;
  _wasSpeakerActive = _isSpeakerActive;
  
  // The robot is either moving or playing audio
  const bool hasRobotNoise = (robotIsMoving || (_isSpeakerActive && kMicData_SpeakerNoiseDisablesMics));

  if (robotStoppedMoving || speakerStoppedPlaying)
  {
    // When the robot has stopped moving (and the gears are no longer making noise) or the speaker has just
    // stopped playing audio, we reset the mic direction confidence values to be based on non-noisy data
    MMIfResetLocationSearch();
  }

  // We only care about checking one channel, and since the channel data is uninterleaved when passed in here,
  // we simply give the start of the buffer as the input to run the vad detection on
  float latestPowerValue = 0.f;
  float latestNoiseFloor = 0.f;
  int activityFlag = 0;
  {
    ANKI_CPU_PROFILE("ProcessVAD");

    // Note while we _can_ pass a confidence value here adjusted while the robot is moving, we'd rather err on the side
    // of always thinking we hear a voice when the robot moves or plays audio from the speaker, so we maximize our
    // chances of hearing any triggers over the noise. So when the robot is moving, ignore the VAD, and instead just set
    // activity to true.
    const float vadConfidence = 1.0f;
    activityFlag = DoSVad(_sVadObject.get(),           // object
                          vadConfidence,               // confidence it is okay to measure noise floor, i.e. no known activity like gear noise
                          (int16_t*)audioChunk);       // pointer to input data
    latestPowerValue = _sVadObject->AvePowerInBlock;
    latestNoiseFloor = _sVadObject->NoiseFloor;
  
    if (hasRobotNoise)
    {
      activityFlag = 1;
    }

    // Keep a counter from the last active vad flag. When it hits 0 don't bother doing
    // the trigger recognition, then reset the counter when the flag is active again
    const auto vadCountdown_ms = kMicData_QuietTimeCooldown_ms;
    const auto vadCountdownLimit = vadCountdown_ms / kTimePerChunk_ms;
    if (activityFlag != 0)
    {
      _vadCountdown = vadCountdownLimit;
    }
    else if (_vadCountdown > 0)
    {
      --_vadCountdown;
    }

    if (_vadCountdown != 0)
    {
      activityFlag = 1;
    }
  }

  // Determine mic processing state
  ProcessingState processingState = _activeProcState;

  if (!_isInLowPowerMode) {
    // Update preferred processing state for robot noise state
    processingState = hasRobotNoise ? ProcessingState::SigEsBeamformingOff : ProcessingState::SigEsBeamformingOn;
  }
  else {
    processingState = kLowPowerModeProcessingState;
  }
  
#if ANKI_DEV_CHEATS
  // Allow overriding (for testing) to force enable or disable mic data processing & force processing state
  if (kMicData_ForceEnableMicDataProc)
  {
    activityFlag = 1;
  }
  else if (kMicData_ForceDisableMicDataProc)
  {
    activityFlag = 0;
  }
  
  // Update to dev process state
  if ((kDevForceProcessState > 0) || (kDevForceProcessState != _currentDevForcedProcesState)) {
    switch (kDevForceProcessState) {
      case 0:
        // Go back to normal operation mode, do nothing
        break;
      case 1:
        processingState = ProcessingState::None;
        break;
      case 2:
        processingState = ProcessingState::NoProcessingSingleMic;
        break;
      case 3:
        processingState = ProcessingState::SigEsBeamformingOff;
        break;
      case 4:
        processingState = ProcessingState::SigEsBeamformingOn;
        break;
      default:
        // Do Nothing
        break;
    }
    _currentDevForcedProcesState = kDevForceProcessState;
  }
  
#endif
  
  // Update State
  SetActiveMicDataProcessingState(processingState);
  bool directionIsAvailable = false;
  
  switch (_activeProcState) {
    case ProcessingState::None:
    {
      // Use raw mic data from single source
      ANKI_CPU_PROFILE("ProcessRawSingleMicrophoneCopy");
      memcpy(bufferOut, audioChunk, sizeof(AudioUtil::AudioSample) * kSamplesPerBlockPerChannel);
      break;
    }
    case ProcessingState::NoProcessingSingleMic:
    {
      // Remove the DC bias and apply some gain to the first mic channel and pass it along
      ANKI_CPU_PROFILE("ProcessSingleMicrophone");
      
      // Our bias is stored as a fixed-point value
      constexpr int iirCoefPower = 10;
      constexpr int iirMult = 1023; // (2 ^ iirCoefPower) - 1
      static int bias = audioChunk[0] << iirCoefPower;
      for (int i=0; i<kSamplesPerBlockPerChannel; ++i)
      {
        // First update our bias with the latest audio sample
        bias = ((bias * iirMult) >> iirCoefPower) + audioChunk[i];
        // Push out the next sample using the updated bias
        bufferOut[i] = audioChunk[i] - (bias >> iirCoefPower);
        // Gain multiplier of 8 gives good results
        bufferOut[i] <<= 3;
      }
      break;
    }
    case ProcessingState::SigEsBeamformingOff:
    case ProcessingState::SigEsBeamformingOn:
    {
      // Signal Essense Processing
      static const std::array<
          AudioUtil::AudioSample, 
          kSamplesPerBlockPerChannel * kNumInputChannels> dummySpeakerOut{};
      {
        ANKI_CPU_PROFILE("ProcessMicrophonesSE");
        // Process the current audio block with SE software
        MMIfProcessMicrophones(dummySpeakerOut.data(), audioChunk, bufferOut);
      }
      directionIsAvailable = true;
      break;
    }
  }

  MicDirectionData result{};
  result.activeState = activityFlag;
  result.latestPowerValue = latestPowerValue;
  result.latestNoiseFloor = latestNoiseFloor;

  // When we know the robot is making noise (via moving or speaker is playing) or not using a Signal Essense processing
  // we clear direction data
  if (hasRobotNoise || !directionIsAvailable)
  {
    result.winningDirection = result.selectedDirection = kDirectionUnknown;
  }
  else
  {
    const auto latestDirection = SEDiagGetUInt16(_bestSearchBeamIndex);
    const auto latestConf = SEDiagGetInt16(_bestSearchBeamConfidence);
    const auto selectedDirection = SEDiagGetUInt16(_selectedSearchBeamIndex);
    const auto selectedConf = SEDiagGetInt16(_selectedSearchBeamConfidence);
    const auto* searchConfState = SEDiagGet(_searchConfidenceState);
    result.winningDirection = latestDirection;
    result.winningConfidence = latestConf;
    result.selectedDirection = selectedDirection;
    result.selectedConfidence = selectedConf;
    const auto* confListSrc = reinterpret_cast<const float*>(searchConfState->u.vp);
    // NOTE currently SE only calculates the 12 main directions (not "unknown" or directly above the mics)
    // so we only copy the 12 main directions
    std::copy(confListSrc, confListSrc + kLastValidIndex + 1, result.confidenceList.begin());
  }
  return result;
}

void MicDataProcessor::ProcessRawLoop()
{
  Anki::Util::SetThreadName(pthread_self(), "MicProcRaw");
  
#if defined(ANKI_PLATFORM_VICOS)
  // Setup the thread's affinity mask
  cpu_set_t cpu_set;
  CPU_ZERO(&cpu_set);
  CPU_SET(2, &cpu_set);
  int error = pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpu_set);
  if (error != 0) {
    LOG_ERROR("MicDataProcessor.ProcessRawLoop", "SetAffinityMaskError %d", error);
  }
#endif
  
  static constexpr uint32_t expectedAudioDropsPerAnimLoop = 7;
  static const uint32_t maxProcTime_ms = expectedAudioDropsPerAnimLoop * maxProcessingTimePerDrop_ms;
  const auto maxProcTime = std::chrono::milliseconds(maxProcTime_ms);
  while (!_processThreadStop)
  {
    ANKI_CPU_TICK("MicDataProcessorRaw", maxProcTime_ms, Util::CpuProfiler::CpuProfilerLoggingTime(kMicDataProcessorRaw_Logging));
    const auto start = std::chrono::steady_clock::now();
  
    // Switch which buffer we're processing if it's empty
    {
      std::lock_guard<std::mutex> lock(_rawMicDataMutex);
      if (_rawAudioBuffers[_rawAudioProcessingIndex].empty())
      {
        _rawAudioProcessingIndex = (_rawAudioProcessingIndex == 1) ? 0 : 1;
      }
    }

    auto& rawAudioToProcess = _rawAudioBuffers[_rawAudioProcessingIndex];
    while (rawAudioToProcess.size() > 0)
    {
      ANKI_CPU_PROFILE("ProcessLoop");

      const auto& nextData = rawAudioToProcess.front();
      const auto* audioChunk = nextData.data;
      
      // Copy the current set of jobs we have for recording audio, so the list can be added to while processing
      // continues
      std::deque<std::shared_ptr<MicDataInfo>> jobs = _micDataSystem->GetMicDataJobs();
      // Collect the raw audio if desired
      for (auto& job : jobs)
      {
        job->CollectRawAudio(audioChunk, kIncomingAudioChunkSize);
      }

      _speechRecognizerSystem->UpdateNotch(audioChunk, kIncomingAudioChunkSize);
      
      // Factory test doesn't need to do any mic processing, it just uses raw data
      if(!FACTORY_TEST)
      {
        // Process the audio into a single channel, and collect it if desired
        (void) ProcessRawAudio(
          nextData.timestamp,
          audioChunk,
          nextData.robotStatusFlags,
          nextData.robotRotationAngle);
      }
      
      _micDataSystem->UpdateMicJobs();
      
      rawAudioToProcess.pop_front();
    }

    const auto end = std::chrono::steady_clock::now();
    const auto elapsedTime = (end - start);
    if (elapsedTime < maxProcTime)
    {
      std::this_thread::sleep_for(maxProcTime - elapsedTime);
    }
  }
}

void MicDataProcessor::MaybeStartAmbientStream(const AudioUtil::AudioSample* samples, size_t nSamples)
{
  static const char* kAmbient = "/run/vic-cloud/xiaozhi-ambient";
  if (access(kAmbient, F_OK) != 0) {
    _ambientHotFrames = 0;
    return;
  }

  struct stat st;
  if (stat(kAmbient, &st) == 0 && st.st_mtime > 0) {
    const time_t age = time(nullptr) - st.st_mtime;
    if (age > 180) {
      unlink(kAmbient);
      _ambientHotFrames = 0;
      LOG_INFO("MicDataProcessor.AmbientExpired",
               "Walking mic closed after %ld s quiet — Hey Vector to talk again",
               static_cast<long>(age));
      return;
    }
  }

  // Official listen, TTS, or a stream already in flight owns the mic.
  if (_micDataSystem->IsOfficialListen() ||
      _micDataSystem->HasStreamingJob() ||
      _micDataSystem->IsMicMuted() ||
      _isSpeakerActive ||
      access("/run/vic-cloud/xiaozhi-busy", F_OK) == 0 ||
      access("/run/xiaozhi-busy", F_OK) == 0 ||
      access("/run/vic-cloud/xiaozhi-relisten", F_OK) == 0 ||
      access("/run/xiaozhi-relisten", F_OK) == 0 ||
      access("/run/vic-cloud/hands-up-round", F_OK) == 0 ||
      access("/run/vic-cloud/dodge-gun-await-bang", F_OK) == 0 ||
      access("/run/vic-cloud/christmas-round", F_OK) == 0) {
    _ambientHotFrames = 0;
    return;
  }
  if (samples == nullptr || nSamples == 0) {
    return;
  }

  double sum = 0.0;
  for (size_t i = 0; i < nSamples; ++i) {
    const double s = static_cast<double>(samples[i]);
    sum += s * s;
  }
  const double rms = std::sqrt(sum / static_cast<double>(nSamples));
  // Standing VAD treats ~200 RMS as voice. Wheel noise while walking is louder,
  // so this floor is about 12 dB hotter and must hold for 200 ms.
  constexpr double kAmbientSpeechRMS = 800.0;
  constexpr int kNeedFrames = 20;
  if (rms >= kAmbientSpeechRMS) {
    if (++_ambientHotFrames >= kNeedFrames) {
      _ambientHotFrames = 0;
      LOG_INFO("MicDataProcessor.AmbientSpeech",
               "rms %.0f — streaming to Xiaozhi without the standing listen", rms);
      _micDataSystem->MarkAmbientStream();
      // 400 ms pre-roll so the start of the word is not cut off. The immediate
      // buffer holds 750 ms, so this stays inside it.
      CreateStreamJob(CloudMic::StreamType::Normal, 400);
    }
  } else if (_ambientHotFrames > 0) {
    --_ambientHotFrames;
  }
}

void MicDataProcessor::MaybeDetectDodgeGunBang(const AudioUtil::AudioSample* samples, size_t nSamples)
{
  static const char* kAwait = "/run/vic-cloud/dodge-gun-await-bang";
  static const char* kBang  = "/run/vic-cloud/dodge-gun-bang";
  static const char* kRms   = "/run/vic-cloud/dodge-gun-rms";
  static int hotFrames = 0;
  static double floorRms = 250.0;
  static double maxRms = 0.0;
  static int chunks = 0;
  static int overFrames = 0;
  static int bestRun = 0;
  static bool sawAwait = false;
  static bool fired = false;
  // Hands-up ready SFX (makeup 8) bleeds into the mics far above kAbsMin.
  // Ignore bang while the speaker is active, then wait ~400ms of quiet.
  static int speakerQuietChunks = 0;
  constexpr int kPostSpeakerQuietChunks = 40; // 40×10ms ≈ 400ms

  if (access(kAwait, F_OK) != 0) {
    hotFrames = 0;
    maxRms = 0.0;
    chunks = 0;
    overFrames = 0;
    bestRun = 0;
    sawAwait = false;
    fired = false;
    floorRms = 250.0;
    speakerQuietChunks = 0;
    return;
  }
  if (samples == nullptr || nSamples == 0) {
    return;
  }

  double sum = 0.0;
  for (size_t i = 0; i < nSamples; ++i) {
    const double s = static_cast<double>(samples[i]);
    sum += s * s;
  }
  const double rms = std::sqrt(sum / static_cast<double>(nSamples));
  if (rms > maxRms) {
    maxRms = rms;
  }
  ++chunks;

  // Microphones INFO is filtered on the robot, so the first await chunk and the
  // bang itself use WARNING. Cloud also reads dodge-gun-rms while it waits.
  if (!sawAwait) {
    sawAwait = true;
    PRINT_NAMED_WARNING("MicDataProcessor.DodgeGunAwait",
                        "await bang — first rms %.0f speaker %d",
                        rms, _isSpeakerActive ? 1 : 0);
  }
  // Same units as the old Xiaozhi bang listen (16 kHz s16le RMS).
  // 2400 so a normal "bằng" is easier to catch. Do not raise this with floor×6:
  // that climbed above the real spike and every await timed out.
  constexpr double kAbsMin = 2400.0;
  constexpr double kMinRMS = 1800.0;
  constexpr int kNeedFrames = 1; // one 10ms chunk. Two chunks missed a short "bằng".
  const double thresh = kAbsMin;
  if (rms >= kAbsMin) {
    ++overFrames;
  }

  if (_isSpeakerActive) {
    speakerQuietChunks = 0;
    hotFrames = 0;
  } else if (speakerQuietChunks < kPostSpeakerQuietChunks) {
    ++speakerQuietChunks;
    hotFrames = 0;
  }
  const bool gated = _isSpeakerActive || speakerQuietChunks < kPostSpeakerQuietChunks;

  if ((chunks % 5) == 0) {
    FILE* rf = std::fopen(kRms, "w");
    if (rf != nullptr) {
      std::fprintf(rf,
                   "rms=%.0f max=%.0f speaker=%d quiet=%d gated=%d chunks=%d thresh=%.0f over=%d run=%d\n",
                   rms, maxRms, _isSpeakerActive ? 1 : 0, speakerQuietChunks,
                   gated ? 1 : 0, chunks, thresh, overFrames, bestRun);
      std::fclose(rf);
    }
  }

  // Cloud deletes a bang written during the short settle. Allow another write
  // if the file is gone, otherwise one early spike latches fired and the real
  // bang never reaches cloud (listen ends peak=0).
  if (fired && access(kBang, F_OK) == 0) {
    return;
  }
  if (fired && access(kBang, F_OK) != 0) {
    fired = false;
    hotFrames = 0;
  }

  // Drop speaker-bleed spikes so ready SFX cannot arm hit/miss by itself.
  if (gated) {
    unlink(kBang);
    return;
  }

  if (rms >= thresh) {
    if (++hotFrames > bestRun) {
      bestRun = hotFrames;
    }
    if (hotFrames >= kNeedFrames) {
      hotFrames = 0;
      fired = true;
      FILE* f = std::fopen(kBang, "w");
      if (f != nullptr) {
        std::fprintf(f, "%.0f\n", rms);
        std::fclose(f);
        PRINT_NAMED_WARNING("MicDataProcessor.DodgeGunBang",
                            "bang rms %.0f thresh %.0f max %.0f — wrote %s",
                            rms, thresh, maxRms, kBang);
      } else {
        fired = false;
        PRINT_NAMED_WARNING("MicDataProcessor.DodgeGunBangWriteFailed",
                            "bang rms %.0f but could not write %s", rms, kBang);
      }
    }
  } else {
    hotFrames = 0;
    if (rms < kMinRMS) {
      floorRms = (0.9 * floorRms) + (0.1 * rms);
      if (floorRms < 80.0) {
        floorRms = 80.0;
      }
    }
  }
}

void MicDataProcessor::ProcessTriggerLoop()
{
  Anki::Util::SetThreadName(pthread_self(), "MicProcTrigger");
  
#if defined(ANKI_PLATFORM_VICOS)
  // Setup the thread's affinity mask
  cpu_set_t cpu_set;
  CPU_ZERO(&cpu_set);
  CPU_SET(1, &cpu_set);
  int error = pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpu_set);
  if (error != 0) {
    LOG_ERROR("MicDataProcessor.ProcessTriggerLoop", "SetAffinityMaskError %d", error);
  }
#endif
  
  while (!_processThreadStop)
  {
    ANKI_CPU_TICK("MicDataProcessorTrigger", maxTriggerProcTime_ms, Util::CpuProfiler::CpuProfilerLoggingTime(kMicDataProcessorTrigger_Logging));
    ANKI_CPU_PROFILE("ProcessTriggerLoop");
    TimedMicData* readyDataSpot = nullptr;
    {
      ANKI_CPU_PROFILE("WaitForData");
      std::unique_lock<std::mutex> lock(_procAudioXferMutex);
      auto dataReadyCheck = [this] () { return _processThreadStop || _procAudioXferCount > 0; };
      _dataReadyCondition.wait(lock, dataReadyCheck);

      // Special case if we're being signalled to shut down
      if (_processThreadStop)
      {
        return;
      }

      // Grab a handle to the next available data that's been processed out of raw but not yet
      // "transferred" to the trigger word recognition processing
      readyDataSpot = &_immediateAudioBuffer[_procAudioRawComplete - _procAudioXferCount];
    }

    const auto& processedAudio = readyDataSpot->audioBlock;
    std::deque<std::shared_ptr<MicDataInfo>> jobs = _micDataSystem->GetMicDataJobs();
    for (auto& job : jobs)
    {
      job->CollectProcessedAudio(processedAudio.data(), processedAudio.size());
    }
    
    // Run the trigger detection, which will use the callback defined above
    {
      ANKI_CPU_PROFILE("RecognizeTriggerWord");
      // Note we skip it if there is no activity as of the latest processed audioblock
      _speechRecognizerSystem->Update(processedAudio.data(),
                                      (unsigned int)processedAudio.size(),
                                      (_micImmediateDirection->GetLatestSample().activeState != 0));
    }

    MaybeStartAmbientStream(processedAudio.data(), processedAudio.size());
    MaybeDetectDodgeGunBang(processedAudio.data(), processedAudio.size());

    // Now we're done using this audio with the recognizer, so let it go
    {
      std::lock_guard<std::mutex> lock(_procAudioXferMutex);
      --_procAudioXferCount;
    }
    _xferAvailableCondition.notify_all();
  }
}
  
void MicDataProcessor::UpdateBeatDetector(const AudioUtil::AudioSample* const samples, const uint32_t nSamples)
{
  ANKI_CPU_PROFILE("BeatDetectorUpdate");

  // Only run the beat detector if we are not in low power mode
  if (_isInLowPowerMode) {
    if (_beatDetector->IsRunning()) {
      _beatDetector->Stop();
    }
  } else {
    if (!_beatDetector->IsRunning()) {
      _beatDetector->Start();
    }
    
    const bool beatDetected = _beatDetector->AddSamples(samples, nSamples);
    if (beatDetected) {
      auto beatMessage = RobotInterface::BeatDetectorState{_beatDetector->GetLatestBeat()};
      auto engineMessage = std::make_unique<RobotInterface::RobotToEngine>(std::move(beatMessage));
      _micDataSystem->SendMessageToEngine(std::move(engineMessage));
    }
  }
}
  
void MicDataProcessor::ProcessMicDataPayload(const RobotInterface::MicData& payload)
{
  // Store off this next job
  std::lock_guard<std::mutex> lock(_rawMicDataMutex);
  if (!_muteMics) {
    // Use whichever buffer is currently _not_ being processed
    auto& bufferToUse = (_rawAudioProcessingIndex == 1) ? _rawAudioBuffers[0] : _rawAudioBuffers[1];
    RobotInterface::MicData& nextJob = bufferToUse.push_back();
    nextJob = payload;
  }
}
  
void MicDataProcessor::MuteMics(bool mute)
{
  std::lock_guard<std::mutex> lock(_rawMicDataMutex);
  _muteMics = mute;
}

void MicDataProcessor::ResetMicListenDirection()
{
  std::lock_guard<std::mutex> lock(_seInteractMutex);
  PolicyDoAutoSearch();
}

float MicDataProcessor::GetIncomingMicDataPercentUsed()
{
  std::lock_guard<std::mutex> lock(_rawMicDataMutex);
  // Use whichever buffer is currently _not_ being processed
  const auto inUseIndex = (_rawAudioProcessingIndex == 1) ? 0 : 1;
  const auto& bufferInUse = _rawAudioBuffers[inUseIndex];
  const auto updatedFullness = ((float)bufferInUse.size()) / ((float)bufferInUse.capacity());
  // Cache the current fullness for this buffer and use the greater of the two buffer fullnesses
  // This way the "fullness" returned is less variable and better covers the worst case
  _rawAudioBufferFullness[inUseIndex] = updatedFullness;
  return MAX(_rawAudioBufferFullness[0], _rawAudioBufferFullness[1]);
}

void MicDataProcessor::SetActiveMicDataProcessingState(MicDataProcessor::ProcessingState state)
{
  // Set the correct flag for Signal Essence lib version
#if SE_V009
  // v009
  static const FallbackFlag_t kEcho_Cancel_Flag = FBF_FORCE_ECHO_CANCEL_WITH_NR;
#else
  // v008
  static const FallbackFlag_t kEcho_Cancel_Flag = FBF_FORCE_ECHO_CANCEL;
#endif
  
  if (state != _activeProcState) {
    if (ENABLE_MIC_PROCESSING_STATE_UPDATE_LOG) {
      LOG_INFO("MicDataProcessor.SetActiveMicDataProcessingState", "Current state '%s' new state '%s'",
                       GetProcessingStateName(_activeProcState), GetProcessingStateName(state));
    }
    
    switch (state) {
      case ProcessingState::None:
      case ProcessingState::NoProcessingSingleMic:
        // Do Nothing
        break;
      case ProcessingState::SigEsBeamformingOff:
      case ProcessingState::SigEsBeamformingOn:
      {
        const bool shouldUseFallbackPolicy = (state == ProcessingState::SigEsBeamformingOff);
        const FallbackFlag_t policySetting = shouldUseFallbackPolicy ? kEcho_Cancel_Flag : FBF_AUTO_SELECT;
        SEDiagSetEnumAsInt(_policyFallbackFlag, policySetting);
        break;
      }
    }
    _activeProcState = state;
  }
}
  
const char* MicDataProcessor::GetProcessingStateName(MicDataProcessor::ProcessingState state) const
{
  switch (state) {
    case ProcessingState::None:
      return "None";
    case ProcessingState::NoProcessingSingleMic:
      return "NoProcessingSingleMic";
    case ProcessingState::SigEsBeamformingOff:
      return "SigEsBeamformingOff";
    case ProcessingState::SigEsBeamformingOn:
      return "SigEsBeamformingOn";
  }
  return "";
}


} // namespace MicData
} // namespace Vector
} // namespace Anki
