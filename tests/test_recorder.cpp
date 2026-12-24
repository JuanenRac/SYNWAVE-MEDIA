// =============================================================================
// SYNWAVE - tests/test_recorder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The recorder on a simulated clock and a simulated disk.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "check.hpp"
#include "synwave/record_service.hpp"

using namespace synwave::media;
using record::Kind;

namespace {

const std::filesystem::path root = std::filesystem::temp_directory_path() / "synwave-recorder-test";
constexpr std::int64_t kDay = 86400000;
constexpr std::int64_t kStart = 20000 * kDay;  // 2024-10-04

std::uint64_t disk = 1ULL << 40;  // the free space of the simulated disk
std::uint64_t free_space(const std::string&) { return disk; }

record::Settings settings(const char* name) {
    record::Settings s;
    s.directory = (root / name).string();
    s.segment_s = 10;
    s.retention_days = 2;
    s.marked_retention_days = 5;
    s.max_bytes = 10000;
    s.min_free_bytes = 100;
    s.mark_before_s = 1;
    s.mark_after_s = 1;
    return s;
}

const std::vector<std::uint8_t> block(1000, 7);

int segments_marks_and_restart() {
    const record::Settings s = settings("a");
    CHECK(record::day_of(kStart) == "2024-10-04" && record::day_of(0) == "1970-01-01");
    {
        record::Recorder r(s, free_space);
        CHECK(!record::Recorder(s, free_space).open({{"../x", Kind::Eti, 0}}).empty());
        CHECK(r.open({{"eti", Kind::Eti, 0}}).empty());
        for (int i = 0; i < 25; ++i) {
            CHECK(r.write(0, block.data(), 100, kStart + i * 1000));
        }
        CHECK(r.list(0, kStart * 2).size() == 3);
        CHECK(r.mark(kStart + 12000, "api", "over \"voltage\"\n"));
        CHECK(r.marks()[0].text == "over  voltage  ");
    }
    record::Recorder again(s, free_space);
    CHECK(again.open({{"eti", Kind::Eti, 0}}).empty());
    const auto list = again.list(0, kStart * 2);
    CHECK(list.size() == 3 && list[0].complete && list[0].bytes == 1000 && list[0].end_ms == kStart + 9000);
    CHECK(!again.marked(list[0]) && again.marked(list[1]) && !again.marked(list[2]));
    CHECK(again.marks().size() == 1 && again.total_bytes() == 2500);
    // Past the retention only the marked one stays, and past the longer one nothing does.
    again.prune(kStart + 3 * kDay);
    CHECK(again.list(0, kStart * 2).size() == 1);
    again.prune(kStart + 6 * kDay);
    CHECK(again.list(0, kStart * 2).empty() && again.marks().empty() && again.total_bytes() == 0);
    return 0;
}

int the_quota_removes_the_oldest_and_marked_last() {
    record::Recorder r(settings("b"), free_space);
    CHECK(r.open({{"eti", Kind::Eti, 0}}).empty());
    CHECK(r.write(0, block.data(), 1000, kStart));
    CHECK(r.mark(kStart, "api", "keep"));
    for (int i = 1; i < 30; ++i) {
        CHECK(r.write(0, block.data(), 1000, kStart + i * 11000));
        CHECK(r.total_bytes() <= 10000);
    }
    const auto list = r.list(0, kStart * 2);
    CHECK(list.front().start_ms == kStart);  // the marked one outlived newer ones
    CHECK(list.size() >= 8 && list[1].start_ms > kStart + 100000);
    return 0;
}

int a_full_disk_stops_the_recording_and_says_so() {
    record::Recorder r(settings("c"), free_space);
    CHECK(r.open({{"eti", Kind::Eti, 0}}).empty());
    CHECK(r.write(0, block.data(), 500, kStart));
    disk = 50;  // below the floor: nothing to remove can help
    CHECK(!r.write(0, block.data(), 500, kStart + 11000));
    CHECK(r.stopped() && r.dropped_bytes() == 500);
    CHECK(r.list(0, kStart * 2).empty());
    disk = 1ULL << 40;
    CHECK(r.write(0, block.data(), 500, kStart + 12000));
    CHECK(!r.stopped());
    return 0;
}

int audio_is_a_wav_and_a_range_is_exported() {
    record::Recorder r(settings("d"), free_space);
    CHECK(r.open({{"audio", Kind::Audio16, 48000}}).empty());
    CHECK(r.write(0, block.data(), 400, kStart));
    CHECK(r.write(0, block.data(), 400, kStart + 1000));
    CHECK(!r.export_range(0, kStart * 2, "", "x").empty());  // the open segment is not copied
    r.roll(kStart + 9999);
    CHECK(!r.export_range(0, kStart * 2, "", "x").empty());
    r.roll(kStart + 10000);  // a quiet stream still gets its segment closed
    const auto list = r.list(0, kStart * 2);
    CHECK(list.size() == 1 && list[0].bytes == 844);
    const std::string wav = synwave::test::read_file((root / "d" / list[0].day / list[0].file).string().c_str());
    CHECK(wav.size() == 844 && wav.compare(0, 4, "RIFF") == 0 && static_cast<unsigned char>(wav[40]) == 0x20 &&
          static_cast<unsigned char>(wav[41]) == 0x03);
    CHECK(!r.export_range(0, kStart * 2, "", "../x").empty());
    CHECK(r.export_range(0, kStart * 2, "", "one").empty());
    CHECK(std::filesystem::exists(root / "d" / "export" / "one" / "manifest.json"));
    CHECK(r.export_range(0, kStart * 2, "", "one") == "that name exists");
    for (int i = 0; i < 20; ++i) {  // the export is the first to go
        CHECK(r.write(0, block.data(), 1000, kStart + 100000 + i * 11000));
    }
    CHECK(!std::filesystem::exists(root / "d" / "export"));
    return 0;
}

int the_service_marks_silence_and_missing_data() {
    record::Config c;
    CHECK(!record::parse_config("directory = x\n", c).empty());
    CHECK(!record::parse_config("audio = tcp:127.0.0.1:39481\n", c).empty());
    CHECK(!record::parse_config("directory = x\nedi = udp:127.0.0.1:1\napi_listen = 0.0.0.0:2\n", c).empty());
    CHECK(record::parse_config("directory = svc\nsegment_s = 10\nmin_free_mb = 1\naudio = tcp:127.0.0.1:39481\n"
                               "audio_format = s16\nsilence_seconds = 2\n",
                               c)
              .empty());
    record::Service s(free_space);
    CHECK(s.open(c, root.string()).empty());
    std::vector<std::uint8_t> data(402, 0);
    for (int i = 0; i < 40; ++i) {
        std::vector<std::uint8_t> one = data;
        s.take(0, one, kStart + i * 100);
    }
    std::vector<std::uint8_t> none;
    s.take(0, none, kStart + 7000);
    s.take(0, none, kStart + 8000);
    CHECK(s.recorder().marks().size() == 2);
    CHECK(s.recorder().marks()[0].text == "silence" && s.recorder().marks()[1].text == "no data");
    CHECK(s.handle({{"type", "marks.get"}, {"to_ms", std::to_string(kStart * 2)}}).find("silence") != std::string::npos);
    CHECK(s.handle({{"type", "list.get"}, {"to_ms", std::to_string(kStart * 2)}}).find("\"stream\":\"audio\"") !=
          std::string::npos);
    CHECK(s.handle({{"action", "mark"}, {"t_ms", std::to_string(kStart)}, {"text", "alarm"}}).find("completed") !=
          std::string::npos);
    CHECK(s.status().find("\"marks\":3") != std::string::npos);
    s.recorder().close();
    CHECK(s.recorder().list(0, kStart * 2)[0].bytes == 44 + 16080);  // whole frames only
    return 0;
}

}  // namespace

int main() {
    std::filesystem::remove_all(root);
    if (segments_marks_and_restart() != 0 || the_quota_removes_the_oldest_and_marked_last() != 0 ||
        a_full_disk_stops_the_recording_and_says_so() != 0 || audio_is_a_wav_and_a_range_is_exported() != 0 ||
        the_service_marks_silence_and_missing_data() != 0) {
        return 1;
    }
    std::filesystem::remove_all(root);
    return 0;
}
