#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QtGlobal>

#include <algorithm>
#include <vector>

// Pure schedule math for the macOS `ti` schedule — kept separate so it can be
// tested without the QObject engine.
namespace Schedule {

struct Slot {
    double time;  // day fraction 0..1
    int frameIndex;
};

struct Selection {
    int bottomIndex = -1;
    int topIndex = -1;
    qreal blendFactor = 0.0;
};

// Build a t-sorted slot list from the raw `ti` array (the plist order is not
// sorted by `t`).
inline std::vector<Slot> sortedSlots(const QJsonArray &schedule)
{
    std::vector<Slot> entries;
    entries.reserve(static_cast<size_t>(schedule.size()));
    for (const QJsonValue &value : schedule) {
        const QJsonObject entry = value.toObject();
        entries.push_back({entry.value(QStringLiteral("t")).toDouble(),
                           entry.value(QStringLiteral("i")).toInt()});
    }
    std::sort(entries.begin(), entries.end(),
              [](const Slot &left, const Slot &right) { return left.time < right.time; });
    return entries;
}

// Pick the two surrounding frames and the blend factor for `dayFraction`,
// with midnight wraparound. `entries` must be sorted ascending by time.
inline Selection select(const std::vector<Slot> &entries, double dayFraction)
{
    Selection selection;
    if (entries.empty()) {
        return selection;
    }

    const size_t count = entries.size();
    size_t bottomPosition = count - 1;  // wraps before the first slot
    for (size_t position = 0; position < count; ++position) {
        if (entries[position].time <= dayFraction) {
            bottomPosition = position;
        }
    }
    const size_t topPosition = (bottomPosition + 1) % count;

    const double bottomTime = entries[bottomPosition].time;
    double topTime = entries[topPosition].time;
    if (topPosition == 0) {
        topTime += 1.0;
    }
    double relativeFraction = dayFraction;
    if (relativeFraction < bottomTime) {
        relativeFraction += 1.0;
    }
    const double span = topTime - bottomTime;

    selection.bottomIndex = entries[bottomPosition].frameIndex;
    selection.topIndex = entries[topPosition].frameIndex;
    selection.blendFactor =
        span > 0.0 ? std::clamp((relativeFraction - bottomTime) / span, 0.0, 1.0) : 0.0;
    return selection;
}

} // namespace Schedule
