// =============================================================================
// SYNWAVE - include/synwave/failover.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstdint>

namespace synwave::media {

// Which of the inputs of a chain goes on: the primary, a reserve source, an emergency file or nothing. It only chooses
// audio; it never changes anything of the transmitter. The caller says for each block what is good and how long it was.

enum class Feed { Primary, Backup, Emergency, Silence };
enum class Selection { Auto, Primary, Backup };

inline const char* feed_name(Feed feed) {
    const char* const names[] = {"primary", "backup", "emergency", "silence"};
    return names[static_cast<int>(feed)];
}

inline const char* selection_name(Selection selection) {
    const char* const names[] = {"auto", "primary", "backup"};
    return names[static_cast<int>(selection)];
}

struct FailoverTimes {
    std::uint32_t loss_ms = 2000;        // a source silent this long is lost
    std::uint32_t emergency_ms = 10000;  // nothing good this long: the emergency file
    std::uint32_t return_ms = 30000;     // the primary good this long: back to it
};

class Failover {
public:
    struct Sources {
        bool primary_good = false;
        bool has_backup = false;
        bool backup_good = false;
        bool has_emergency = false;
    };

    struct Change {
        bool changed = false;
        Feed from = Feed::Primary;
        Feed to = Feed::Primary;
        const char* reason = "";
    };

    explicit Failover(const FailoverTimes& times = {}) : times_(times) {}

    Feed feed() const { return feed_; }
    Selection selection() const { return selection_; }
    void select(Selection selection) { selection_ = selection; }

    Change step(const Sources& now, std::uint32_t ms) {
        count(now.primary_good, primary_good_, primary_bad_, ms);
        count(now.has_backup && now.backup_good, backup_good_, backup_bad_, ms);
        dead_ = now.primary_good || (now.has_backup && now.backup_good) ? 0 : add(dead_, ms);
        if (selection_ == Selection::Primary) {
            return go(Feed::Primary, "selected");
        }
        if (selection_ == Selection::Backup && now.has_backup) {
            return go(Feed::Backup, "selected");
        }
        const bool backup_ready = now.has_backup && now.backup_good;
        if (feed_ == Feed::Primary) {
            if (primary_bad_ < times_.loss_ms) {
                return {};
            }
            if (backup_ready) {
                return go(Feed::Backup, "primary lost");
            }
        } else {
            if (primary_good_ >= times_.return_ms) {
                return go(Feed::Primary, "primary back");
            }
            if (feed_ == Feed::Backup) {
                if (backup_bad_ < times_.loss_ms) {
                    return {};
                }
                if (now.primary_good) {
                    return go(Feed::Primary, "backup lost");
                }
            } else if (backup_ready && backup_good_ >= times_.loss_ms) {
                return go(Feed::Backup, "backup back");
            }
        }
        if (dead_ >= times_.emergency_ms) {
            return now.has_emergency ? go(Feed::Emergency, "no source") : go(Feed::Silence, "no source");
        }
        return {};
    }

private:
    static std::uint32_t add(std::uint32_t total, std::uint32_t ms) {
        return total > 0x7FFFFFFFU - ms ? 0x7FFFFFFFU : total + ms;
    }

    static void count(bool good, std::uint32_t& good_ms, std::uint32_t& bad_ms, std::uint32_t ms) {
        good_ms = good ? add(good_ms, ms) : 0;
        bad_ms = good ? 0 : add(bad_ms, ms);
    }

    Change go(Feed to, const char* reason) {
        if (to == feed_) {
            return {};
        }
        const Change change{true, feed_, to, reason};
        feed_ = to;
        return change;
    }

    FailoverTimes times_;
    Feed feed_ = Feed::Primary;
    Selection selection_ = Selection::Auto;
    std::uint32_t primary_good_ = 0;
    std::uint32_t primary_bad_ = 0;
    std::uint32_t backup_good_ = 0;
    std::uint32_t backup_bad_ = 0;
    std::uint32_t dead_ = 0;
};

}  // namespace synwave::media
