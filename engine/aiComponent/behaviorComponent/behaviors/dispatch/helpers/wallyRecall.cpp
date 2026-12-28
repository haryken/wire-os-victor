/**
 * File: wallyRecall.cpp
 *
 * Description: WallyOS. See wallyRecall.h.
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/dispatch/helpers/wallyRecall.h"

#include "json/json.h"
#include "util/fileUtils/fileUtils.h"
#include "util/logging/logging.h"

#include <chrono>
#include <ctime>
#include <map>
#include <sys/stat.h>

#define LOG_CHANNEL "Behaviors"

namespace Anki {
namespace Vector {
namespace WallyRecall {

namespace {
  const char*  kDir        = "/data/data/com.anki.victor/persistent/wally";
  const char*  kFile       = "/data/data/com.anki.victor/persistent/wally/cooldowns.json";
  const double kClockValid = 1.7e9;          // before this the clock isn't set yet (no network time)
  const double kMaxAhead_s = 24.0 * 3600.0;  // further ahead than this: bad clock, ignore
  const float  kMinStore_s = 60.0f;          // shorter cooldowns are not worth a write
  const double kWriteGap_s = 60.0;           // at most one write a minute

  struct Recent { double at = 0.0; std::vector<std::string> names; };

  struct Store {
    bool loaded = false;
    bool dirty  = false;
    double lastWrite_s = -1.0e9;             // steady clock
    std::map<std::string, double> expiry;    // key -> wall-clock expiry (s since epoch)
    std::map<std::string, Recent> recent;
    ~Store();
  };

  double WallNow() { return static_cast<double>( std::time(nullptr) ); }
  bool ClockValid() { return WallNow() > kClockValid; }
  double SteadyNow()
  {
    using namespace std::chrono;
    return duration<double>( steady_clock::now().time_since_epoch() ).count();
  }

  void Load(Store& s)
  {
    s.loaded = true;
    const std::string str = Util::FileUtils::ReadFile( kFile );
    if( str.empty() ) {
      return;
    }
    Json::Value root;
    Json::Reader reader;
    if( !reader.parse(str, root) || !root.isObject() ) {
      LOG_WARNING("WallyRecall.Corrupt", "ignoring %s, starting fresh", kFile);
      return;
    }
    const Json::Value& cd = root["cooldowns"];
    if( cd.isObject() ) {
      for( const auto& k : cd.getMemberNames() ) {
        if( cd[k].isNumeric() ) { s.expiry[k] = cd[k].asDouble(); }
      }
    }
    const Json::Value& rc = root["recent"];
    if( rc.isObject() ) {
      for( const auto& k : rc.getMemberNames() ) {
        const Json::Value& e = rc[k];
        if( !e.isObject() || !e["at"].isNumeric() || !e["names"].isArray() ) { continue; }
        Recent r;
        r.at = e["at"].asDouble();
        for( const auto& n : e["names"] ) {
          if( n.isString() ) { r.names.push_back( n.asString() ); }
        }
        s.recent[k] = r;
      }
    }
    LOG_INFO("WallyRecall.Loaded", "%zu cooldowns, %zu recent lists", s.expiry.size(), s.recent.size());
  }

  Store& Get()
  {
    static Store s;
    if( !s.loaded ) { Load(s); }
    return s;
  }

  bool Valid(double t, double now) { return (t > now) && (t <= now + kMaxAhead_s); }

  void Write(Store& s, bool log)
  {
    s.dirty = false;
    s.lastWrite_s = SteadyNow();
    if( !ClockValid() ) {
      return;
    }
    const double now = WallNow();
    Json::Value root(Json::objectValue);
    Json::Value& cd = root["cooldowns"];
    cd = Json::Value(Json::objectValue);
    for( auto it = s.expiry.begin(); it != s.expiry.end(); ) {
      if( !Valid(it->second, now) ) { it = s.expiry.erase(it); continue; }
      cd[it->first] = static_cast<Json::Int64>( it->second );
      ++it;
    }
    Json::Value& rc = root["recent"];
    rc = Json::Value(Json::objectValue);
    for( auto it = s.recent.begin(); it != s.recent.end(); ) {
      if( !Valid(it->second.at + kMaxAhead_s, now) ) { it = s.recent.erase(it); continue; }
      Json::Value e(Json::objectValue);
      e["at"] = static_cast<Json::Int64>( it->second.at );
      e["names"] = Json::Value(Json::arrayValue);
      for( const auto& n : it->second.names ) { e["names"].append(n); }
      rc[it->first] = e;
      ++it;
    }
    Json::FastWriter writer;
    mkdir(kDir, 0755);
    const bool ok = Util::FileUtils::WriteFileAtomic( kFile, writer.write(root) );
    if( log && !ok ) {
      LOG_WARNING("WallyRecall.WriteFailed", "%s", kFile);
    }
  }

  // a clean shutdown that misses the explicit Flush still saves (no logging this late)
  Store::~Store() { if( loaded && dirty ) { Write(*this, false); } }
}

float Remaining_s(const std::string& key)
{
  if( !ClockValid() ) {
    return -1.0f;
  }
  Store& s = Get();
  const auto it = s.expiry.find(key);
  if( it == s.expiry.end() ) {
    return 0.0f;
  }
  const double now = WallNow();
  if( !Valid(it->second, now) ) {
    return 0.0f;
  }
  return static_cast<float>( it->second - now );
}

void SetRemaining(const std::string& key, float remaining_s)
{
  if( !ClockValid() ) {
    return;
  }
  Store& s = Get();
  if( remaining_s < kMinStore_s || remaining_s > kMaxAhead_s ) {
    if( s.expiry.erase(key) > 0 ) { s.dirty = true; }
    return;
  }
  s.expiry[key] = WallNow() + remaining_s;
  s.dirty = true;
}

bool GetRecent(const std::string& key, std::vector<std::string>& names)
{
  names.clear();
  if( !ClockValid() ) {
    return false;
  }
  Store& s = Get();
  const auto it = s.recent.find(key);
  const double now = WallNow();
  if( it != s.recent.end() && (it->second.at <= now) && (now - it->second.at < kMaxAhead_s) ) {
    names = it->second.names;
  }
  return true;
}

void SetRecent(const std::string& key, const std::vector<std::string>& names)
{
  if( !ClockValid() ) {
    return;
  }
  Store& s = Get();
  Recent& r = s.recent[key];
  r.at = WallNow();
  if( r.names != names ) {
    r.names = names;
    s.dirty = true;
  }
}

void Tick()
{
  Store& s = Get();
  if( s.dirty && (SteadyNow() - s.lastWrite_s >= kWriteGap_s) ) {
    Write(s, true);
  }
}

void Flush()
{
  Store& s = Get();
  if( s.dirty ) {
    Write(s, true);
  }
}

}
}
}
