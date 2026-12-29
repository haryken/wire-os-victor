/**
 * Play the Wild West whistle, Formula One run, and How-bad clip from vic-anim.
 * System banks stay unchanged.
 */

#include "cozmoAnim/animation/wallyShowAudio.h"

#include "util/logging/logging.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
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

constexpr const char* kPlayPcm = "/run/vic-anim/wally_show_play.pcm";
constexpr const char* kPlayer = "/anki/bin/xiaozhi-play";
constexpr const char* kSettingsPath =
    "/data/data/com.anki.victor/persistent/jdocs/vic.RobotSettings.json";

const char* kRoots[] = {
    "/anki/data/assets/cozmo_resources/cloudless/sfx/wally-shows",
    "/anki/data/assets/cozmo_resources/wireos-sfx/wally-shows",
    "/anki/data/assets/cozmo_resources/cloudless/wireos-sfx/wally-shows",
};

struct ShowClip {
  const char* anim;
  const char* file;
  int delayMs;
};

const ShowClip kShows[] = {
    {"anim_wally_wildwest_01", "wildwest.pcm", 0},
    {"anim_wally_f1_01", "f1.pcm", 0},
    {"anim_wally_howbad_01", "howbad.pcm", 300},
    {"anim_wally_fx_selfdestruct_01", "selfdestruct.pcm", 0},
    {"anim_wally_fx_selfdestruct_boom_01", "selfdestruct_boom.pcm", 0},
};

std::mutex gMutex;
std::thread gWorker;
std::atomic<bool> gStop{false};
pid_t gPlayerPid = -1;
bool gRunning = false;
std::string gFile;
int gDelayMs = 0;

const ShowClip* FindShow(const std::string& animName)
{
  for (const ShowClip& show : kShows) {
    if (animName == show.anim) {
      return &show;
    }
  }
  return nullptr;
}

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

bool BluetoothRouteOn()
{
  std::ifstream in("/tmp/wire-bt-route");
  char ch = 0;
  return static_cast<bool>(in) && in.get(ch) && ch == '1';
}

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

std::string FindClip(const std::string& file)
{
  for (const char* root : kRoots) {
    const std::string path = std::string(root) + "/" + file;
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && st.st_size > 0) {
      return path;
    }
  }
  return std::string();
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
  for (size_t i = 0; i + 1 < pcm.size(); i += 2) {
    const int16_t sample = static_cast<int16_t>(pcm[i] | (pcm[i + 1] << 8));
    int scaled = static_cast<int>(std::lround(static_cast<double>(sample) * scale));
    if (scaled > 32767) {
      scaled = 32767;
    } else if (scaled < -32768) {
      scaled = -32768;
    }
    pcm[i] = static_cast<uint8_t>(scaled & 0xff);
    pcm[i + 1] = static_cast<uint8_t>((scaled >> 8) & 0xff);
  }
}

void KillPlayerLocked()
{
  if (gPlayerPid > 0) {
    kill(gPlayerPid, SIGTERM);
  }
}

void PlayWorker()
{
  std::string file;
  int delayMs = 0;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    file = gFile;
    delayMs = gDelayMs;
  }

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(delayMs);
  while (!gStop.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  if (gStop.load()) {
    return;
  }

  const std::string clip = FindClip(file);
  if (clip.empty()) {
    PRINT_NAMED_WARNING("WallyShow.AudioMissing", "%s not found", file.c_str());
    return;
  }

  std::vector<uint8_t> pcm;
  if (!ReadFile(clip, pcm) || pcm.size() < 2) {
    PRINT_NAMED_WARNING("WallyShow.AudioReadFailed", "could not read %s", clip.c_str());
    return;
  }

  const int vol = ReadMasterVolume();
  double scale = ScaleForVolume(vol);
  // Mute silences the robot speaker. Bluetooth playback bypasses that mixer,
  // so a muted robot still needs these clips on the connected speaker.
  if (scale <= 0.0 && BluetoothRouteOn()) {
    scale = ScaleForVolume(3);
  }
  if (scale <= 0.0 || gStop.load()) {
    return;
  }

  ScalePcm(pcm, scale);
  RestoreSystemRx(vol);

  mkdir("/run/vic-anim", 0775);
  {
    std::ofstream out(kPlayPcm, std::ios::binary | std::ios::trunc);
    if (!out) {
      PRINT_NAMED_WARNING("WallyShow.AudioWriteFailed", "could not write %s", kPlayPcm);
      return;
    }
    out.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size()));
  }

  if (gStop.load()) {
    unlink(kPlayPcm);
    return;
  }

  const pid_t pid = fork();
  if (pid == 0) {
    execl(kPlayer, "xiaozhi-play", kPlayPcm, static_cast<char*>(nullptr));
    _exit(127);
  }
  if (pid < 0) {
    PRINT_NAMED_WARNING("WallyShow.AudioForkFailed", "could not start %s", kPlayer);
    unlink(kPlayPcm);
    return;
  }

  {
    std::lock_guard<std::mutex> lock(gMutex);
    gPlayerPid = pid;
  }
  PRINT_NAMED_WARNING("WallyShow.AudioStart",
                      "clip=%s master_volume=%d scale=%.3f bytes=%zu",
                      clip.c_str(), vol, scale, pcm.size());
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
  unlink(kPlayPcm);
  PRINT_NAMED_WARNING("WallyShow.AudioStop", "show audio finished");
}

} // namespace

void StartWallyShowAudio(const std::string& animName)
{
  const ShowClip* show = FindShow(animName);
  if (show == nullptr) {
    return;
  }
  StopWallyShowAudio();
  {
    std::lock_guard<std::mutex> lock(gMutex);
    gStop.store(false);
    gFile = show->file;
    gDelayMs = show->delayMs;
    gRunning = true;
    gWorker = std::thread(PlayWorker);
  }
}

void StopWallyShowAudio()
{
  std::thread worker;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gRunning && !gWorker.joinable()) {
      unlink(kPlayPcm);
      return;
    }
    gStop.store(true);
    KillPlayerLocked();
    worker = std::move(gWorker);
    gRunning = false;
  }
  if (worker.joinable()) {
    worker.join();
  }
  unlink(kPlayPcm);
}

} // namespace Vector
} // namespace Anki
