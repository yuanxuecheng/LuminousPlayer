// lp-core JSON 与 M01 ffprobe 解析单测
#include "lp/ffprobe_probe.h"
#include "lp/json.h"

#include "mini_test.h"

using namespace lp;

TEST_CASE("json / 解析与取值：嵌套对象、数组、转义、Unicode、科学计数") {
  const std::string text = R"json({
    "name": "把声音\u653e\u8fdb\u623f\u95f4",
    "ok": true, "n": null, "neg": -12.5, "exp": 1.5e3,
    "arr": [1, "two", {"k": [true, false]}, []],
    "obj": {"a": {"b": 7}}
  })json";
  Json j;
  std::string err;
  REQUIRE(Json::parse(text, j, &err));
  CHECK(j.isObject());
  CHECK(j.getString("name") == "把声音放进房间");
  CHECK(j.find("ok") && j.find("ok")->asBool());
  CHECK(j.find("n") && j.find("n")->isNull());
  CHECK_NEAR(j.getNumber("neg"), -12.5, 1e-12);
  CHECK_NEAR(j.getNumber("exp"), 1500.0, 1e-9);
  const Json* arr = j.find("arr");
  REQUIRE(arr && arr->isArray());
  CHECK_EQ(arr->size(), size_t(4));
  CHECK_NEAR(arr->at(0).asNumber(), 1.0, 1e-12);
  CHECK(arr->at(1).asString() == "two");
  CHECK(arr->at(2).find("k") && arr->at(2).find("k")->at(1).asBool() == false);
  CHECK_EQ(arr->at(3).size(), size_t(0));
  CHECK_NEAR(j.find("obj")->find("a")->getNumber("b"), 7.0, 1e-12);
  CHECK(j.getString("missing", "dflt") == "dflt");
  CHECK_EQ(j.getInt("exp", 0), int64_t(1500));
}

TEST_CASE("json / 非法输入返回 false 并报错") {
  Json j;
  std::string err;
  CHECK(!Json::parse("{", j, &err));
  CHECK(!err.empty());
  CHECK(!Json::parse("{\"a\":1} trailing", j, &err));
  CHECK(!Json::parse("[1,2,]", j, &err));
  CHECK(Json::parse("  []  ", j, &err) && j.isArray() && j.size() == 0);
  CHECK(Json::parse("null", j, &err) && j.isNull());
  CHECK(Json::parse("\"\\ud83d\\ude00\"", j, &err) && j.asString() == "\xF0\x9F\x98\x80");
}

TEST_CASE("json / dump 后重新解析等价") {
  Json o = Json::makeObject();
  o["s"] = Json::makeString("line1\n\"quoted\"\\");
  o["n"] = Json::makeNumber(3.25);
  o["b"] = Json::makeBool(true);
  Json a = Json::makeArray();
  a.push(Json::makeNumber(1));
  a.push(Json::makeNull());
  o["a"] = std::move(a);
  const std::string compact = o.dump();
  const std::string pretty = o.dump(2);
  Json r1, r2;
  REQUIRE(Json::parse(compact, r1));
  REQUIRE(Json::parse(pretty, r2));
  CHECK(r1.getString("s") == "line1\n\"quoted\"\\");
  CHECK(r1.find("b") && r1.find("b")->asBool());
  CHECK_NEAR(r1.getNumber("n"), 3.25, 1e-12);
  CHECK(r1.find("a")->at(1).isNull());
  CHECK(r2.getString("s") == r1.getString("s"));
}

TEST_CASE("probe / 合成 ffprobe JSON：MP4 + EAC3(Atmos) + HEVC + 封面流") {
  const char* text = R"json({
    "streams": [
      {"index": 0, "codec_type": "video", "codec_name": "hevc", "profile": "Main 10",
       "disposition": {"default": 1, "attached_pic": 0}},
      {"index": 1, "codec_type": "audio", "codec_name": "eac3",
       "profile": "Dolby Digital Plus + Dolby Atmos", "codec_tag_string": "ec-3",
       "sample_rate": "48000", "channels": 6, "channel_layout": "5.1(side)",
       "bit_rate": "768000", "disposition": {"default": 1},
       "tags": {"language": "eng", "handler_name": "SoundHandler"}},
      {"index": 2, "codec_type": "video", "codec_name": "mjpeg", "disposition": {"attached_pic": 1}},
      {"index": 3, "codec_type": "audio", "codec_name": "ac3", "profile": "Dolby Digital",
       "sample_rate": "48000", "channels": 2, "channel_layout": "stereo", "disposition": {"default": 0},
       "tags": {"language": "zho"}}
    ],
    "format": {
      "format_name": "mov,mp4,m4a,3gp,3g2,mj2", "format_long_name": "QuickTime / MOV",
      "duration": "123.456000", "size": "104857600", "bit_rate": "6800000",
      "tags": {"major_brand": "isom"}
    }
  })json";
  ic::MediaInfo info;
  std::string err;
  REQUIRE(parseFfprobeJson(text, "a.mp4", info, &err));
  CHECK(info.container == ic::Container::Mp4);
  CHECK_NEAR(info.durationSec, 123.456, 1e-6);
  CHECK_EQ(info.sizeBytes, int64_t(104857600));
  CHECK_EQ(info.bitrate, int64_t(6800000));
  REQUIRE(info.tracks.size() == 3); // 封面图被剔除
  CHECK(info.tracks[0].type == ic::TrackType::Video && info.tracks[0].codec == ic::Codec::Hevc);
  const ic::TrackInfo& a = info.tracks[1];
  CHECK(a.type == ic::TrackType::Audio);
  CHECK(a.codec == ic::Codec::Eac3);
  CHECK_EQ(a.streamIndex, int64_t(1));
  CHECK_EQ(a.sampleRate, 48000);
  CHECK_EQ(a.channels, 6);
  CHECK(a.layoutName == "5.1(side)");
  CHECK_EQ(a.channelMask, uint64_t(0x60F));
  CHECK(a.hasJOC);
  CHECK(a.language == "eng");
  CHECK_EQ(a.bitrate, int64_t(768000));
  CHECK(info.tracks[2].codec == ic::Codec::Ac3 && !info.tracks[2].hasJOC);
  CHECK(info.conf == ic::ProbeConfidence::Medium);
  bool unverified = false;
  for (const auto& w : info.warnings) unverified |= (w.code == "WARN_JOC_UNVERIFIED");
  CHECK(unverified);
  REQUIRE(info.firstAudio() != nullptr);
  CHECK(info.firstAudio()->streamIndex == 1);
}

TEST_CASE("probe / TrueHD 只能给 Maybe（PRD §6.1.2）；MKV/MOV/WAV 容器识别") {
  {
    const char* text = R"json({
      "streams": [{"index": 0, "codec_type": "audio", "codec_name": "truehd",
                   "profile": "Dolby TrueHD + Dolby Atmos", "sample_rate": "48000", "channels": 8,
                   "channel_layout": "7.1"}],
      "format": {"format_name": "matroska,webm", "duration": "60.0"}
    })json";
    ic::MediaInfo info;
    REQUIRE(parseFfprobeJson(text, "a.mkv", info));
    CHECK(info.container == ic::Container::Mkv);
    REQUIRE(info.tracks.size() == 1);
    CHECK(info.tracks[0].codec == ic::Codec::TrueHd);
    CHECK(info.tracks[0].hasMAT == ic::MatchLevel::Maybe); // 绝不能是 Yes
    CHECK_EQ(info.tracks[0].channelMask, uint64_t(0x63F));
  }
  {
    const char* text = R"json({"streams": [], "format": {"format_name": "mov,mp4,m4a,3gp,3g2,mj2",
                           "tags": {"major_brand": "qt  "}}})json";
    ic::MediaInfo info;
    REQUIRE(parseFfprobeJson(text, "a.mov", info));
    CHECK(info.container == ic::Container::Mov);
  }
  {
    const char* text = R"json({"streams": [{"index": 0, "codec_type": "audio", "codec_name": "pcm_s24le",
                           "sample_rate": "48000", "channels": 6, "channel_layout": "5.1"}],
                           "format": {"format_name": "wav", "duration": "10.0"}})json";
    ic::MediaInfo info;
    REQUIRE(parseFfprobeJson(text, "a.wav", info));
    CHECK(info.container == ic::Container::Wav);
    CHECK(info.tracks[0].codec == ic::Codec::Pcm);
    CHECK_EQ(info.tracks[0].channelMask, uint64_t(0x3F));
  }
  {
    Json bad;
    std::string err;
    CHECK(!Json::parse("not json", bad, &err));
    ic::MediaInfo info;
    CHECK(!parseFfprobeJson("{\"streams\":[]}", "x.bin", info)); // 缺 format
  }
}

TEST_CASE("probe / WAVE 掩码表（PRD 附录 C）") {
  CHECK_EQ(waveMaskFromLayout("mono"), uint64_t(0x4));
  CHECK_EQ(waveMaskFromLayout("stereo"), uint64_t(0x3));
  CHECK_EQ(waveMaskFromLayout("5.1"), uint64_t(0x3F));
  CHECK_EQ(waveMaskFromLayout("5.1(side)"), uint64_t(0x60F));
  CHECK_EQ(waveMaskFromLayout("7.1"), uint64_t(0x63F));
  CHECK_EQ(waveMaskFromLayout("5.1.4"), uint64_t(0x2D03F)); // FL FR FC LFE BL BR + TFL TFR TBL TBR
  CHECK_EQ(waveMaskFromLayout("7.1.4"), uint64_t(0x2D63F)); // PRD 附录 C 经验值：+SL SR
  CHECK_EQ(waveMaskFromLayout("unknown-layout"), uint64_t(0));
}