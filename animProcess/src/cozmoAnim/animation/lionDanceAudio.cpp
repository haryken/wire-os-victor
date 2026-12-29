/**
 * Play the 30s lion-dance PCM from vic-anim, tied to anim_voice_lion_dance_01.
 * The clip is raw 16 kHz mono s16le on MultiMedia2, the same path cloud used
 * before. Wwise has no bank for this song, so the animation lifecycle is what
 * keeps music and motion together.
 */

#include "cozmoAnim/animation/lionDanceAudio.h"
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

constexpr const char* kLionAnimName = "anim_voice_lion_dance_01";
constexpr const char* kPlayFlag = "/run/vic-anim/lion-dance-audio";
constexpr const char* kPlayPcm = "/run/vic-anim/lion_dance_play.pcm";
constexpr const char* kPlayer = "/anki/bin/xiaozhi-play";
constexpr const char* kSettingsPath =
    "/data/data/com.anki.victor/persistent/jdocs/vic.RobotSettings.json";

const char* kClipPaths[] = {
    "/anki/data/assets/cozmo_resources/cloudless/sfx/lion_dance/lion_dance.pcm",
    "/anki/data/assets/cozmo_resources/wireos-sfx/lion_dance/lion_dance.pcm",
    "/anki/data/assets/cozmo_resources/cloudless/wireos-sfx/lion_dance/lion_dance.pcm",
};

std::mutex gMutex;
std::condition_variable gCv;
std::thread gWorker;
std::atomic<bool> gStop{false};
pid_t gPlayerPid = -1;
bool gRunning = false;
bool gPlay = false;
bool gAudioSettled = false;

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

// Medium applies scale 0.282. Makeup 8.0 (raised with hands-up from 6.0) puts
// Medium louder than the source clip; the limiter holds peaks under full scale.
// Keep lion and hands-up / dodge-gun at the same makeup so both shows match.
constexpr double kLionMakeupGain = 8.0;
constexpr double kLionLimitCeiling = 0.95 * 32767.0;
constexpr double kLionLimitRelease = 0.08;

bool BluetoothRouteOn()
{
  std::ifstream in("/tmp/wire-bt-route");
  char ch = 0;
  return static_cast<bool>(in) && in.get(ch) && ch == '1';
}

// Same Robot_Vic_Volume curve cloud used for this clip. High is the 1.0 reference.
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

const char* FindClip()
{
  for (const char* path : kClipPaths) {
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) {
      return path;
    }
  }
  return nullptr;
}

bool ReadFile(const char* path, std::vector<uint8_t>& out)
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
  double reduce = 1.0;
  for (size_t i = 0; i + 1 < pcm.size(); i += 2) {
    const int16_t sample = static_cast<int16_t>(pcm[i] | (pcm[i + 1] << 8));
    const double boosted = static_cast<double>(sample) * scale;
    const double magnitude = std::fabs(boosted);
    const double needed = magnitude > kLionLimitCeiling ? (kLionLimitCeiling / magnitude) : 1.0;
    if (needed < reduce) {
      reduce = needed;
    } else {
      reduce += (1.0 - reduce) * kLionLimitRelease;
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

void ClearPlayFiles()
{
  unlink(kPlayFlag);
  unlink(kPlayPcm);
}

void MarkShowActive()
{
  mkdir("/run/vic-anim", 0775);
  std::ofstream flag(kPlayFlag, std::ios::trunc);
  flag << "1\n";
}

void HoldShowUntilStopped()
{
  MarkShowActive();
  while (!gStop.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  ClearPlayFiles();
}

void KillPlayerLocked()
{
  if (gPlayerPid > 0) {
    kill(gPlayerPid, SIGTERM);
  }
}

void MarkAudioSettled()
{
  std::lock_guard<std::mutex> lock(gMutex);
  gAudioSettled = true;
  gCv.notify_all();
}

void PlayWorker()
{
  MarkShowActive();
  const char* clip = FindClip();
  if (clip == nullptr) {
    PRINT_NAMED_WARNING("LionDance.AudioMissing", "lion_dance.pcm not found");
    MarkAudioSettled();
    HoldShowUntilStopped();
    return;
  }

  std::vector<uint8_t> pcm;
  if (!ReadFile(clip, pcm) || pcm.size() < 2) {
    PRINT_NAMED_WARNING("LionDance.AudioReadFailed", "could not read %s", clip);
    MarkAudioSettled();
    HoldShowUntilStopped();
    return;
  }

  const int vol = ReadMasterVolume();
  double scale = ScaleForVolume(vol);
  // Mute silences the robot speaker. Bluetooth playback bypasses that mixer.
  if (scale <= 0.0 && BluetoothRouteOn()) {
    scale = ScaleForVolume(3);
  }
  if (scale <= 0.0 || gStop.load()) {
    MarkAudioSettled();
    if (scale <= 0.0) {
      HoldShowUntilStopped();
    } else {
      ClearPlayFiles();
    }
    return;
  }

  // Scale and restore the speaker before the lion face starts, so the first
  // animation frame and the first speaker write happen together.
  ScalePcm(pcm, kLionMakeupGain * scale);
  RestoreSystemRx(vol);

  {
    std::ofstream out(kPlayPcm, std::ios::binary | std::ios::trunc);
    if (!out) {
      PRINT_NAMED_WARNING("LionDance.AudioWriteFailed", "could not write %s", kPlayPcm);
      MarkAudioSettled();
      HoldShowUntilStopped();
      return;
    }
    out.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size()));
  }

  PRINT_NAMED_WARNING("LionDance.AudioReady",
                      "master_volume=%d scale=%.3f makeup=%.2f bytes=%zu",
                      vol, scale, kLionMakeupGain, pcm.size());

  {
    std::unique_lock<std::mutex> lock(gMutex);
    gCv.wait(lock, [] { return gPlay || gStop.load(); });
  }

  if (gStop.load()) {
    ClearPlayFiles();
    MarkAudioSettled();
    return;
  }

  const pid_t pid = fork();
  if (pid == 0) {
    execl(kPlayer, "xiaozhi-play", kPlayPcm, static_cast<char*>(nullptr));
    _exit(127);
  }
  if (pid < 0) {
    PRINT_NAMED_WARNING("LionDance.AudioForkFailed", "could not start %s", kPlayer);
    MarkAudioSettled();
    HoldShowUntilStopped();
    return;
  }

  {
    std::lock_guard<std::mutex> lock(gMutex);
    gPlayerPid = pid;
  }
  PRINT_NAMED_WARNING("LionDance.AudioStart",
                      "master_volume=%d scale=%.3f makeup=%.2f bytes=%zu",
                      vol, scale, kLionMakeupGain, pcm.size());
  MarkAudioSettled();
  if (gStop.load()) {
    kill(pid, SIGTERM);
  }

  int status = 0;
  waitpid(pid, &status, 0);

  {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gPlayerPid == pid) {
      gPlayerPid = -1;
    }
  }
  ClearPlayFiles();
  PRINT_NAMED_WARNING("LionDance.AudioStop", "lion dance audio finished");
}

} // namespace

void StopLionDanceAudio()
{
  std::thread worker;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gRunning && !gWorker.joinable()) {
      ClearPlayFiles();
      return;
    }
    gStop.store(true);
    gPlay = true;
    KillPlayerLocked();
    gCv.notify_all();
    worker = std::move(gWorker);
    gRunning = false;
  }
  if (worker.joinable()) {
    worker.join();
  }
  ClearPlayFiles();
}

void PrepareLionDanceAudio(const std::string& animName)
{
  if (animName != kLionAnimName) {
    return;
  }
  StopLionDanceAudio();
  std::lock_guard<std::mutex> lock(gMutex);
  gStop.store(false);
  gPlay = false;
  gAudioSettled = false;
  gRunning = true;
  gWorker = std::thread(PlayWorker);
}

void StartLionDanceAudio(const std::string& animName)
{
  if (animName != kLionAnimName) {
    return;
  }

  bool needPrepare = false;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    needPrepare = !gRunning;
  }
  if (needPrepare) {
    PrepareLionDanceAudio(animName);
  }

  // Hold the first animation frame until the player is running, so the face
  // and the speaker start together. Keep draining engine messages meanwhile.
  {
    std::lock_guard<std::mutex> lock(gMutex);
    gPlay = true;
    gCv.notify_all();
  }
  while (true) {
    {
      std::lock_guard<std::mutex> lock(gMutex);
      if (gAudioSettled || gStop.load() || !gRunning) {
        break;
      }
    }
    AnimProcessMessages::DrainEngineMessages();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

} // namespace Vector
} // namespace Anki
