/**
 * Play original Cozmo dog/cat imitation clips from vic-anim.
 * System banks stay unchanged; only the missing pet event IDs are handled here.
 */

#include "cozmoAnim/animation/petAudio.h"

#include "util/logging/logging.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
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

constexpr uint32_t kBarkEvent = 3056349377u;
constexpr uint32_t kMeowEvent = 629947316u;
constexpr uint32_t kGrowlEvent = 2361443718u;
constexpr uint32_t kHowlEvent = 1083767857u;
constexpr uint32_t kRoarEvent = 4176723711u;
constexpr uint32_t kRoarEndEvent = 4112591521u;

constexpr const char* kPlayPcm = "/run/vic-anim/pet_play.pcm";
constexpr const char* kPlayer = "/anki/bin/xiaozhi-play";
constexpr const char* kSettingsPath =
    "/data/data/com.anki.victor/persistent/jdocs/vic.RobotSettings.json";

const char* kClipDirs[] = {
    "/anki/data/assets/cozmo_resources/cloudless/sfx/pets",
    "/anki/data/assets/cozmo_resources/wireos-sfx/pets",
    "/anki/data/assets/cozmo_resources/cloudless/wireos-sfx/pets",
};

std::mutex gMutex;
std::thread gWorker;
std::atomic<bool> gStop{false};
pid_t gPlayerPid = -1;
bool gRunning = false;
std::string gPrefix;

const char* PrefixForEvent(uint32_t eventId)
{
  switch (eventId) {
    case kBarkEvent: return "bark_";
    case kMeowEvent: return "meow_";
    case kGrowlEvent: return "growl_";
    case kHowlEvent: return "howl_";
    case kRoarEvent: return "roar_";
    case kRoarEndEvent: return "roar_end_";
    default: return nullptr;
  }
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

bool HasPrefix(const char* name, const std::string& prefix)
{
  return std::string(name).compare(0, prefix.size(), prefix) == 0;
}

bool EndsWithPcm(const char* name)
{
  const std::string text(name);
  return text.size() > 4 && text.compare(text.size() - 4, 4, ".pcm") == 0;
}

std::string PickClip(const std::string& prefix)
{
  for (const char* dirPath : kClipDirs) {
    DIR* dir = opendir(dirPath);
    if (dir == nullptr) {
      continue;
    }
    std::vector<std::string> matches;
    while (dirent* entry = readdir(dir)) {
      if (!HasPrefix(entry->d_name, prefix) || !EndsWithPcm(entry->d_name)) {
        continue;
      }
      // roar_ must not also pick roar_end_ clips.
      if (prefix == "roar_" && HasPrefix(entry->d_name, "roar_end_")) {
        continue;
      }
      matches.push_back(std::string(dirPath) + "/" + entry->d_name);
    }
    closedir(dir);
    if (matches.empty()) {
      continue;
    }
    std::mt19937 rng(static_cast<unsigned>(std::random_device{}()));
    std::uniform_int_distribution<size_t> pick(0, matches.size() - 1);
    return matches[pick(rng)];
  }
  return std::string();
}

void KillPlayerLocked()
{
  if (gPlayerPid > 0) {
    kill(gPlayerPid, SIGTERM);
  }
}

void PlayWorker()
{
  std::string prefix;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    prefix = gPrefix;
  }

  const std::string clip = PickClip(prefix);
  if (clip.empty()) {
    PRINT_NAMED_WARNING("PetAudio.Missing", "no PCM for %s", prefix.c_str());
    return;
  }

  std::vector<uint8_t> pcm;
  if (!ReadFile(clip.c_str(), pcm) || pcm.size() < 2) {
    PRINT_NAMED_WARNING("PetAudio.ReadFailed", "could not read %s", clip.c_str());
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
      PRINT_NAMED_WARNING("PetAudio.WriteFailed", "could not write %s", kPlayPcm);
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
    PRINT_NAMED_WARNING("PetAudio.ForkFailed", "could not start %s", kPlayer);
    unlink(kPlayPcm);
    return;
  }

  {
    std::lock_guard<std::mutex> lock(gMutex);
    gPlayerPid = pid;
  }
  PRINT_NAMED_WARNING("PetAudio.Start",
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
  PRINT_NAMED_WARNING("PetAudio.Stop", "pet audio finished");
}

} // namespace

bool PlayPetAudioEvent(uint32_t eventId)
{
  const char* prefix = PrefixForEvent(eventId);
  if (prefix == nullptr) {
    return false;
  }

  StopPetAudio();
  {
    std::lock_guard<std::mutex> lock(gMutex);
    gStop.store(false);
    gPrefix = prefix;
    gRunning = true;
    gWorker = std::thread(PlayWorker);
  }
  PRINT_NAMED_WARNING("PetAudio.Event", "event=%u prefix=%s", eventId, prefix);
  return true;
}

void StopPetAudio()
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
