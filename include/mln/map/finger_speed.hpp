#pragma once

#include <mln/util/geometry.hpp>

#include <algorithm>
#include <deque>
#include <iterator>

namespace mln {

/// The speed fingers lift at, from where they were over the last moments of a gesture.
class FingerSpeed {
public:
    /// Seconds before the lift the speed is measured over.
    static constexpr double window = 0.06;
    /// A lift is told up to this long after the last move of a finger still moving.
    static constexpr double liftDelay = 0.02;

    void reset() { samples.clear(); }

    void add(double seconds, Point<double> at) {
        if (!samples.empty() && seconds <= samples.back().seconds) {
            samples.back().at = at;
            return;
        }
        samples.push_back({seconds, at});
        // one sample from before the window stays, to measure it whole
        while (samples.size() > 2 && samples[1].seconds < seconds - window - liftDelay) {
            samples.pop_front();
        }
    }

    bool measures() const { return samples.size() > 1; }

    /// A second's way at the lift; zero for a finger that had come to rest.
    Point<double> whenLifted(double seconds) const {
        if (!measures()) {
            return {0, 0};
        }
        const double end = std::max(samples.back().seconds, seconds - liftDelay);
        const double start = std::max(samples.front().seconds, end - window);
        return end > start ? (at(end) - at(start)) / (end - start) : Point<double>{0, 0};
    }

private:
    struct Sample {
        double seconds;
        Point<double> at;
    };

    Point<double> at(double seconds) const {
        const auto after = std::find_if(
            samples.begin(), samples.end(), [&](const Sample& sample) { return sample.seconds >= seconds; });
        if (after == samples.end()) {
            return samples.back().at;
        }
        if (after == samples.begin()) {
            return after->at;
        }
        const auto before = std::prev(after);
        const double share = (seconds - before->seconds) / (after->seconds - before->seconds);
        return before->at + (after->at - before->at) * share;
    }

    std::deque<Sample> samples;
};

} // namespace mln
