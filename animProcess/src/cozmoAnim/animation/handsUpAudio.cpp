/**
 * Play hands-up / dodge-gun PCM from vic-anim.
 * Ready audio is tied to anim_voice_hands_up_01. Dodge and bang audio are
 * prepared from cloud requests, then started with the matching FX frame.
 * Wwise has no bank for these clips, so the visual lifecycle keeps sound and
 * picture together. Cloud does not play these files.
 */

#include "cozmoAnim/animation/handsUpAudio.h"
#include "cozmoAnim/animProcessMessages.h"

#include "util/logging/logging.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace Anki {
namespace Vector {
namespace {

constexpr const char* kReadyAnimName = "anim_voice_hands_up_01";
constexpr const char* kStatusPath = "/run/vic-anim/hands-up-audio";
constexpr const char* kRequestPath = "/run/vic-cloud/hands-up-audio-req";
constexpr const char* kRoundFlag = "/run/vic-cloud/hands-up-round";
constexpr const char* kPlayPcm = "/run/vic-anim/hands_up_play.pcm";
constexpr const char* kNextPcm = "/run/vic-anim/hands_up_next.pcm";
constexpr const char* kPlayer = "/anki/bin/xiaozhi-play";
constexpr const char* kSettingsPath =
    "/data/data/com.anki.victor/persistent/jdocs/vic.RobotSettings.json";

const char* kClipDirs[] = {
    "/anki/data/assets/cozmo_resources/cloudless/sfx/hands_up",
    "/anki/data/assets/cozmo_resources/wireos-sfx/hands_up",
    "/anki/data/assets/cozmo_resources/cloudless/wireos-sfx/hands_up",
};

std::mutex gMutex;
std::condition_variable gCv;
std::thread gReadyWorker;
std::thread gPlayerWaiter;
std::thread gService;
std::atomic<bool> gReadyStop{false};
std::atomic<bool> gServiceStop{false};
std::atomic<bool> gServiceStarted{false};
pid_t gPlayerPid = -1;
bool gReadyRunning = false;
bool gReadyPlay = false;
bool gReadySettled = false;
bool gReadyPrepared = false;
int gLastSeq = -1;
std::string gPreparedClip;
std::string gPlayingClip;

int ReadMasterVolume()
{
  std::ifstream in(kSettingsPath);
  if (!in) {
    return 3;
  }
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::string key = "\"master_volume\"";
  const auto pos = text.find(key);
  if (pos == std::string::npos) {
    return 3;
  }
  const auto colon = text.find(':', pos + key.size());
  if (colon == std::string::npos) {
    return 3;
  }
  int vol = 3;
  if (std::sscanf(text.c_str() + colon + 1, "%d", &vol) != 1) {
    return 3;
  }
  if (vol < 0 || vol > 5) {
    return 3;
  }
  return vol;
}

// Same makeup + limiter as lion dance. Raised together with lion from 6.0 → 8.0
// so both shows stay at the same loudness. Limiter holds peaks under full scale.
constexpr double kHandsUpMakeupGain = 8.0;
constexpr double kHandsUpLimitCeiling = 0.95 * 32767.0;
constexpr double kHandsUpLimitRelease = 0.08;

bool BluetoothRouteOn()
{
  std::ifstream in("/tmp/wire-bt-route");
  char ch = 0;
  return static_cast<bool>(in) && in.get(ch) && ch == '1';
}

// Same Robot_Vic_Volume curve cloud used for these clips. High is the 1.0 reference.
double ScaleForVolume(int vol)
{
  switch (vol) {
    case 0: return 0.0;
    case 1: return std::pow(10.0, (-19.0 - 3.0) / 20.0);
    case 2: return std::pow(10.0, (-14.0 - 3.0) / 20.0);
    case 3: return std::pow(10.0, (-8.0 - 3.0) / 20.0);
    case 4: return std::pow(10.0, (-3.0 - 3.0) / 20.0);
    case 5: return 1.0;
    default: return std::pow(10.0, (-8.0 - 3.0) / 20.0);
  }
}

const char* RxGainForVolume(int vol)
{
  switch (vol) {
    case 0: return "0";
    case 1: return "52";
    case 2: return "62";
    case 3: return "72";
    case 4: return "78";
    case 5: return "84";
    default: return "72";
  }
}

void TinymixSet(const char* control, const char* value)
{
  const pid_t pid = fork();
  if (pid == 0) {
    execlp("tinymix", "tinymix", "set", control, value, static_cast<char*>(nullptr));
    _exit(127);
  }
  if (pid > 0) {
    int status = 0;
    waitpid(pid, &status, 0);
  }
}

void RestoreSystemRx(int vol)
{
  const char* gain = RxGainForVolume(vol);
  TinymixSet("RX1 Digital Volume", gain);
  TinymixSet("RX2 Digital Volume", gain);
  TinymixSet("RX3 Digital Volume", gain);
  TinymixSet("PRI_MI2S_RX Audio Mixer MultiMedia1", "1");
  TinymixSet("PRI_MI2S_RX Audio Mixer MultiMedia2", "1");
}

bool FindClip(const char* name, std::string& out)
{
  for (const char* dir : kClipDirs) {
    std::string path = std::string(dir) + "/" + name;
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && st.st_size > 0) {
      out = path;
      return true;
    }
  }
  return false;
}

bool ReadFile(const std::string& path, std::vector<uint8_t>& out)
{
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  if (size <= 0) {
    return false;
  }
  in.seekg(0, std::ios::beg);
  out.resize(static_cast<size_t>(size));
  in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
  return static_cast<bool>(in) || in.eof();
}

void ScalePcm(std::vector<uint8_t>& pcm, double scale)
{
  if (pcm.size() < 2) {
    return;
  }
  double reduce = 1.0;
  for (size_t i = 0; i + 1 < pcm.size(); i += 2) {
    const int16_t sample = static_cast<int16_t>(pcm[i] | (pcm[i + 1] << 8));
    const double boosted = static_cast<double>(sample) * scale;
    const double magnitude = std::fabs(boosted);
    const double needed = magnitude > kHandsUpLimitCeiling ? (kHandsUpLimitCeiling / magnitude) : 1.0;
    if (needed < reduce) {
      reduce = needed;
    } else {
      reduce += (1.0 - reduce) * kHandsUpLimitRelease;
    }
    int scaled = static_cast<int>(std::lround(boosted * reduce));
    if (scaled > 32767) {
      scaled = 32767;
    } else if (scaled < -32768) {
      scaled = -32768;
    }
    pcm[i] = static_cast<uint8_t>(scaled & 0xff);
    pcm[i + 1] = static_cast<uint8_t>((scaled >> 8) & 0xff);
  }
}

bool WritePcm(const char* path, const std::vector<uint8_t>& pcm)
{
  mkdir("/run/vic-anim", 0775);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  out.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size()));
  return static_cast<bool>(out);
}

void PublishStatus(int seq, const char* state, const char* clip)
{
  std::string playing;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    playing = gPlayingClip;
  }
  mkdir("/run/vic-anim", 0775);
  std::ofstream out(kStatusPath, std::ios::trunc);
  out << "seq=" << seq << "\nstate=" << state << "\nclip=" << clip << "\n";
  if (!playing.empty()) {
    out << "playing=" << playing << "\n";
  }
}

void ClearStatus()
{
  unlink(kStatusPath);
  unlink(kPlayPcm);
  unlink(kNextPcm);
}

void KillPlayerLocked()
{
  if (gPlayerPid > 0) {
    kill(gPlayerPid, SIGTERM);
  }
}

void JoinPlayerWaiter()
{
  std::thread waiter;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    waiter = std::move(gPlayerWaiter);
  }
  if (waiter.joinable()) {
    waiter.join();
  }
}

void StopPlayback()
{
  {
    std::lock_guard<std::mutex> lock(gMutex);
    KillPlayerLocked();
  }
  JoinPlayerWaiter();
  std::lock_guard<std::mutex> lock(gMutex);
  gPlayerPid = -1;
  gPlayingClip.clear();
}

bool LoadNamedClip(const std::string& clip, std::vector<uint8_t>& pcm)
{
  if (clip == "ready") {
    std::string startPath;
    if (!FindClip("hands_up_start.pcm", startPath) || !ReadFile(startPath, pcm) || pcm.size() < 2) {
      PRINT_NAMED_WARNING("HandsUp.AudioMissing", "hands_up_start.pcm not found");
      return false;
    }
    std::string stayPath;
    std::vector<uint8_t> stay;
    if (FindClip("hands_up_stay.pcm", stayPath) && ReadFile(stayPath, stay) && stay.size() >= 2) {
      pcm.insert(pcm.end(), stay.begin(), stay.end());
    }
    return true;
  }

  const char* file = nullptr;
  if (clip == "dodge") {
    file = "hands_up_dodge.pcm";
  } else if (clip == "bang") {
    file = "hands_up_bang.pcm";
  }
  if (file == nullptr) {
    PRINT_NAMED_WARNING("HandsUp.AudioMissing", "unknown clip %s", clip.c_str());
    return false;
  }
  std::string path;
  if (!FindClip(file, path) || !ReadFile(path, pcm) || pcm.size() < 2) {
    PRINT_NAMED_WARNING("HandsUp.AudioMissing", "%s not found", file);
    return false;
  }
  return true;
}

bool PrepareClipFile(const std::string& clip, const char* dest, int seq)
{
  std::vector<uint8_t> pcm;
  if (!LoadNamedClip(clip, pcm)) {
    gPreparedClip.clear();
    PublishStatus(seq, "ready", clip.c_str());
    return false;
  }

  const int vol = ReadMasterVolume();
  double scale = ScaleForVolume(vol);
  // Mute silences the robot speaker. Bluetooth playback bypasses that mixer.
  if (scale <= 0.0 && BluetoothRouteOn()) {
    scale = ScaleForVolume(3);
  }
  if (scale <= 0.0) {
    gPreparedClip.clear();
    PRINT_NAMED_WARNING("HandsUp.AudioReady",
                        "clip=%s master_volume=%d scale=0 muted", clip.c_str(), vol);
    PublishStatus(seq, "ready", clip.c_str());
    return false;
  }

  ScalePcm(pcm, kHandsUpMakeupGain * scale);
  RestoreSystemRx(vol);
  if (!WritePcm(dest, pcm)) {
    PRINT_NAMED_WARNING("HandsUp.AudioWriteFailed", "could not write %s", dest);
    gPreparedClip.clear();
    PublishStatus(seq, "ready", clip.c_str());
    return false;
  }

  gPreparedClip = clip;
  PRINT_NAMED_WARNING("HandsUp.AudioReady",
                      "clip=%s master_volume=%d scale=%.3f makeup=%.2f bytes=%zu",
                      clip.c_str(), vol, scale, kHandsUpMakeupGain, pcm.size());
  PublishStatus(seq, "ready", clip.c_str());
  return true;
}

void ReapPlayer(pid_t pid, std::string clip)
{
  int status = 0;
  waitpid(pid, &status, 0);
  std::lock_guard<std::mutex> lock(gMutex);
  if (gPlayerPid == pid) {
    gPlayerPid = -1;
    if (gPlayingClip == clip) {
      gPlayingClip.clear();
    }
    PRINT_NAMED_WARNING("HandsUp.AudioStop", "clip=%s finished", clip.c_str());
  }
}

bool StartPreparedClip(const std::string& clip, int seq)
{
  StopPlayback();

  if (gPreparedClip != clip) {
    if (!PrepareClipFile(clip, kPlayPcm, seq)) {
      PublishStatus(seq, "playing", clip.c_str());
      return false;
    }
  } else if (access(kNextPcm, R_OK) == 0 && clip != "ready") {
    // Bang was prepared while dodge was still on the speaker.
    rename(kNextPcm, kPlayPcm);
  }

  if (gPreparedClip != clip || access(kPlayPcm, R_OK) != 0) {
    PublishStatus(seq, "playing", clip.c_str());
    return false;
  }

  const pid_t pid = fork();
  if (pid == 0) {
    execl(kPlayer, "xiaozhi-play", kPlayPcm, static_cast<char*>(nullptr));
    _exit(127);
  }
  if (pid < 0) {
    PRINT_NAMED_WARNING("HandsUp.AudioForkFailed", "could not start %s", kPlayer);
    PublishStatus(seq, "playing", clip.c_str());
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(gMutex);
    gPlayerPid = pid;
    gPlayingClip = clip;
    gPlayerWaiter = std::thread(ReapPlayer, pid, clip);
  }
  PRINT_NAMED_WARNING("HandsUp.AudioStart", "clip=%s", clip.c_str());
  PublishStatus(seq, "playing", clip.c_str());
  return true;
}

void MarkReadySettled()
{
  std::lock_guard<std::mutex> lock(gMutex);
  gReadySettled = true;
  gCv.notify_all();
}

void ReadyWorker()
{
  const bool prepared = PrepareClipFile("ready", kPlayPcm, 0);
  {
    std::lock_guard<std::mutex> lock(gMutex);
    gReadyPrepared = prepared;
  }

  {
    std::unique_lock<std::mutex> lock(gMutex);
    gCv.wait(lock, [] { return gReadyPlay || gReadyStop.load(); });
  }

  if (gReadyStop.load()) {
    MarkReadySettled();
    return;
  }

  if (prepared) {
    StartPreparedClip("ready", 0);
  } else {
    PublishStatus(0, "playing", "ready");
  }
  MarkReadySettled();
}

void StopReadyWorker()
{
  std::thread worker;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gReadyRunning && !gReadyWorker.joinable()) {
      return;
    }
    gReadyStop.store(true);
    gReadyPlay = true;
    gCv.notify_all();
    worker = std::move(gReadyWorker);
    gReadyRunning = false;
  }
  if (worker.joinable()) {
    worker.join();
  }
}

bool ReadRequest(int& seq, std::string& op, std::string& clip)
{
  std::ifstream in(kRequestPath);
  if (!in) {
    return false;
  }
  std::string line;
  seq = -1;
  op.clear();
  clip.clear();
  while (std::getline(in, line)) {
    if (line.compare(0, 4, "seq=") == 0) {
      seq = std::atoi(line.c_str() + 4);
    } else if (line.compare(0, 3, "op=") == 0) {
      op = line.substr(3);
    } else if (line.compare(0, 5, "clip=") == 0) {
      clip = line.substr(5);
    }
  }
  return seq >= 0 && !op.empty();
}

void HandleRequest(int seq, const std::string& op, const std::string& clip)
{
  if (op == "prepare") {
    // Keep the current speaker clip. Bang is prepared onto the next file
    // while dodge is still playing.
    const char* dest = kPlayPcm;
    {
      std::lock_guard<std::mutex> lock(gMutex);
      if (gPlayerPid > 0) {
        dest = kNextPcm;
      }
    }
    PrepareClipFile(clip, dest, seq);
    return;
  }
  if (op == "start") {
    StartPreparedClip(clip, seq);
    return;
  }
  if (op == "stop") {
    StopPlayback();
    gPreparedClip.clear();
    ClearStatus();
    PRINT_NAMED_WARNING("HandsUp.AudioStop", "clip=%s stopped", clip.c_str());
  }
}

void ServiceLoop()
{
  while (!gServiceStop.load()) {
    int seq = -1;
    std::string op;
    std::string clip;
    if (ReadRequest(seq, op, clip) && seq != gLastSeq) {
      gLastSeq = seq;
      HandleRequest(seq, op, clip);
    }

    // If the round flag is gone, a leftover dodge or bang clip must stop.
    if (access(kRoundFlag, F_OK) != 0) {
      bool playingFx = false;
      {
        std::lock_guard<std::mutex> lock(gMutex);
        playingFx = (gPlayingClip == "dodge" || gPlayingClip == "bang");
      }
      if (playingFx) {
        StopPlayback();
        gPreparedClip.clear();
        ClearStatus();
        PRINT_NAMED_WARNING("HandsUp.AudioStop", "round ended");
      }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

} // namespace

void EnsureHandsUpAudioService()
{
  if (gServiceStarted.exchange(true)) {
    return;
  }
  gServiceStop.store(false);
  gService = std::thread(ServiceLoop);
  gService.detach();
}

void StopHandsUpReadyAudio()
{
  StopReadyWorker();
  StopPlayback();
  // Cloud may have staged dodge onto kNextPcm while ready was still playing.
  // Keep that file so bang → FX can start without another scale/tinymix pass.
  std::string staged;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    if ((gPreparedClip == "dodge" || gPreparedClip == "bang") &&
        access(kNextPcm, R_OK) == 0) {
      staged = gPreparedClip;
    }
  }
  unlink(kPlayPcm);
  unlink(kStatusPath);
  if (!staged.empty()) {
    rename(kNextPcm, kPlayPcm);
    gPreparedClip = staged;
    PublishStatus(0, "ready", staged.c_str());
    PRINT_NAMED_WARNING("HandsUp.AudioReady",
                        "clip=%s kept after ready stop", staged.c_str());
    return;
  }
  gPreparedClip.clear();
  unlink(kNextPcm);
}

void PrepareHandsUpReadyAudio(const std::string& animName)
{
  if (animName != kReadyAnimName) {
    return;
  }
  EnsureHandsUpAudioService();
  StopHandsUpReadyAudio();
  std::lock_guard<std::mutex> lock(gMutex);
  gReadyStop.store(false);
  gReadyPlay = false;
  gReadySettled = false;
  gReadyPrepared = false;
  gReadyRunning = true;
  gReadyWorker = std::thread(ReadyWorker);
}

void StartHandsUpReadyAudio(const std::string& animName)
{
  if (animName != kReadyAnimName) {
    return;
  }

  bool needPrepare = false;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    needPrepare = !gReadyRunning;
  }
  if (needPrepare) {
    PrepareHandsUpReadyAudio(animName);
  }

  // Hold the first animation frame until the player is running, so the lift
  // and the speaker start together. Keep draining engine messages meanwhile.
  {
    std::lock_guard<std::mutex> lock(gMutex);
    gReadyPlay = true;
    gCv.notify_all();
  }
  while (true) {
    {
      std::lock_guard<std::mutex> lock(gMutex);
      if (gReadySettled || gReadyStop.load() || !gReadyRunning) {
        break;
      }
    }
    AnimProcessMessages::DrainEngineMessages();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

} // namespace Vector
} // namespace Anki
