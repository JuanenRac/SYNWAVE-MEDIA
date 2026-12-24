// =============================================================================
// SYNWAVE - tests/test_failover.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The reserve source: the rules on a simulated clock, the service with files, its event log and its local interface.
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "check.hpp"
#include "synwave/service.hpp"

using namespace synwave::media;

namespace {

const std::filesystem::path dir = std::filesystem::temp_directory_path() / "synwave-failover-test";

// `seconds` of raw s16 stereo, loud or silent.
void raw(const char* name, double seconds, int level) {
    std::ofstream out(dir / name, std::ios::binary);
    for (int n = 0; n < static_cast<int>(seconds * 48000) * 2; ++n) {
        out.put(static_cast<char>(level & 0xFF));
        out.put(static_cast<char>((level >> 8) & 0xFF));
    }
}

void run(Failover& f, const Failover::Sources& s, int seconds) {
    for (int i = 0; i < seconds * 100; ++i) {
        f.step(s, 10);
    }
}

int rules() {
    Failover f;
    Failover::Sources s{true, true, true, true};
    run(f, s, 5);
    CHECK(f.feed() == Feed::Primary);
    s.primary_good = false;
    run(f, s, 1);
    CHECK(f.feed() == Feed::Primary);  // a short gap changes nothing
    run(f, s, 2);
    CHECK(f.feed() == Feed::Backup);
    s.primary_good = true;
    run(f, s, 29);
    CHECK(f.feed() == Feed::Backup);
    run(f, s, 2);
    CHECK(f.feed() == Feed::Primary);
    s.primary_good = s.backup_good = false;
    run(f, s, 9);
    CHECK(f.feed() == Feed::Primary);
    run(f, s, 2);
    CHECK(f.feed() == Feed::Emergency);
    s.backup_good = true;
    run(f, s, 3);
    CHECK(f.feed() == Feed::Backup);
    s.backup_good = false;
    s.primary_good = true;
    run(f, s, 3);
    CHECK(f.feed() == Feed::Primary);  // better than silence, without waiting
    f.select(Selection::Backup);
    run(f, s, 1);
    CHECK(f.feed() == Feed::Backup);
    f.select(Selection::Auto);
    Failover nothing;
    run(nothing, {false, false, false, false}, 11);
    CHECK(nothing.feed() == Feed::Silence);
    return 0;
}

int service_switches_and_logs() {
    raw("quiet.raw", 1.0, 0);
    raw("reserve.raw", 1.0, 8000);
    service::Config c;
    CHECK(!service::parse_config("input = tone:1000\nfailover = on\n", c).empty());
    CHECK(!service::parse_config("input = tone:1000\napi_listen = 0.0.0.0:39471\n", c).empty());
    CHECK(service::parse_config("input = tone:1000\nbackup_input = tone:500\n", c).empty() && !c.failover);  // off
    CHECK(service::parse_config("input = file:quiet.raw\nbackup_input = file:reserve.raw\nfailover = on\n"
                                "events_file = events.jsonl\nselection_file = selection.txt\n"
                                "api_listen = 127.0.0.1:39471\n",
                                c)
              .empty());
    {
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        s.set_clock(1000);
        for (int i = 0; i < 300; ++i) {
            s.tick();
        }
        CHECK(s.feed() == Feed::Backup);
        CHECK(!s.silent());
        CHECK(s.status().find("\"source\":\"backup\"") != std::string::npos);
        const std::string log = synwave::test::read_file((dir / "events.jsonl").string().c_str());
        CHECK(log.find("{\"t\":1000,\"event\":\"switch\",\"from\":\"primary\",\"to\":\"backup\"") != std::string::npos);
        CHECK(s.handle({{"type", "events.get"}}).find("primary lost") != std::string::npos);
        CHECK(s.handle({{"action", "select"}, {"source", "primary"}}).find("completed") != std::string::npos);
        CHECK(s.handle({{"action", "select"}, {"source", "nothing"}}).find("rejected") != std::string::npos);

        // Over the socket, one line each way.
        CHECK(tcp::detail::startup());
        const tcp::Handle client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in to{};
        CHECK(tcp::to_address({"127.0.0.1", 39471}, to));
        CHECK(connect(client, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0);
        const std::string ask = "{\"v\":1,\"type\":\"status.get\"}\n";
        CHECK(send(client, ask.data(), static_cast<int>(ask.size()), 0) == static_cast<int>(ask.size()));
        for (int i = 0; i < 5; ++i) {
            s.serve();
        }
        std::string answer(4096, '\0');
        const long got = static_cast<long>(recv(client, answer.data(), static_cast<int>(answer.size()), 0));
        CHECK(got > 0 && answer.find("\"selection\":\"primary\"") != std::string::npos);
        tcp::Handle handle = client;
        tcp::detail::shut(handle);
    }
    service::Service again;  // the hand choice is kept across a restart
    CHECK(again.open(c, dir.string()).empty());
    CHECK(again.status().find("\"selection\":\"primary\"") != std::string::npos);
    return 0;
}

int requests() {
    std::map<std::string, std::string> r;
    CHECK(api::parse_request("{\"v\":1,\"type\":\"list.get\",\"from_ms\":5}", r) && r["from_ms"] == "5");
    for (const char* bad : {"", "{}", "{\"v\":2}", "{\"v\":1", "{\"v\":1}x", "{\"v\":1,\"v\":1}",
                            "{\"v\":1,\"a\":\"\\n\"}", "{\"v\":1,\"a\":{}}", "GET / HTTP/1.1"}) {
        CHECK(!api::parse_request(bad, r));
    }
    return 0;
}

}  // namespace

int main() {
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    if (rules() != 0 || service_switches_and_logs() != 0 || requests() != 0) {
        return 1;
    }
    std::filesystem::remove_all(dir);
    return 0;
}
