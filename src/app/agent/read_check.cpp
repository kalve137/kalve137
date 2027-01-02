// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/methods.h"

#include "app/session/design_session.h"
#include "geometry/modeling.h"
#include "geometry/shapes.h"

#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <variant>

namespace kalve137::app::agent {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kTouching = 1e-4;
constexpr double kNoOverlap = 1e-6;
constexpr std::size_t kMostUnchecked = 50;

struct Boxed {
    const core::Body* body = nullptr;
    Bnd_Box box;
};

struct Pair {
    const core::Body* a = nullptr;
    const core::Body* b = nullptr;
    double extent = 0.0;
};

bool reachInto(const Bnd_Box& a, const Bnd_Box& b)
{
    const gp_Pnt lowA = a.CornerMin();
    const gp_Pnt highA = a.CornerMax();
    const gp_Pnt lowB = b.CornerMin();
    const gp_Pnt highB = b.CornerMax();
    for (int axis = 1; axis <= 3; ++axis) {
        if (std::min(highA.Coord(axis), highB.Coord(axis)) - std::max(lowA.Coord(axis), lowB.Coord(axis)) < kTouching) {
            return false;
        }
    }
    return true;
}

std::vector<Pair> closePairs(const DesignSession& session)
{
    std::vector<Boxed> bodies;
    for (const core::Body& body : session.model().bodies) {
        if (session.isBodyVisible(body.key()) && geometry::holdsSolid(body.shape)) {
            if (const Bnd_Box box = geometry::geometryBox(body.shape); !box.IsVoid()) {
                bodies.push_back({&body, box});
            }
        }
    }
    std::vector<Pair> pairs;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            if (reachInto(bodies[i].box, bodies[j].box)) {
                pairs.push_back({bodies[i].body, bodies[j].body,
                                 std::max(bodies[i].box.SquareExtent(), bodies[j].box.SquareExtent())});
            }
        }
    }
    std::ranges::stable_sort(pairs, {}, &Pair::extent);
    return pairs;
}

bool shouldBeSolid(const DesignSession& session, core::BodyKey key)
{
    const core::Document& document = session.document();
    for (std::size_t steps = 0; steps < document.features().size(); ++steps) {
        const core::Feature* feature = document.find(key.feature);
        if (feature == nullptr) {
            return true;
        }
        if (const auto* import = std::get_if<core::ImportFeature>(&feature->data)) {
            const auto part = static_cast<std::size_t>(key.part);
            return part >= import->parts.size() || geometry::holdsSolid(import->parts[part].shape);
        }
        const auto* move = std::get_if<core::MoveFeature>(&feature->data);
        if (move == nullptr) {
            return true;
        }
        const std::vector<int>& copies = move->bodies.numbers();
        const auto copy = std::ranges::find(copies, key.part);
        if (copy == copies.end()) {
            return true;
        }
        key = move->bodies.items().at(static_cast<std::size_t>(copy - copies.begin())).key;
    }
    return true;
}

Json unfinished(const std::vector<std::string>& refs, const std::string& message)
{
    return {{"refs", refs}, {"message", message}};
}

struct Checked {
    int bodies = 0;
    int surfaceBodies = 0;
    int hiddenBodies = 0;
    int pairsGivenUp = 0;
};

class Check {
public:
    explicit Check(const OpenDesign& design) : m_design(&design), m_start(Clock::now()) {}

    Json invalidBodies()
    {
        Json invalid = Json::array();
        bool movedOn = false;
        for (const core::Body& body : m_design->session->model().bodies) {
            if (!geometry::holdsSolid(body.shape)) {
                ++m_checked.surfaceBodies;
                if (shouldBeSolid(*m_design->session, body.key())) {
                    invalid.push_back(problem(body, "The body should be a solid but has only surfaces"));
                }
                continue;
            }
            if (!m_design->session->isBodyVisible(body.key())) {
                ++m_checked.hiddenBodies;
            }
            std::optional<bool>& valid = m_design->memo->of(body).valid;
            if (!valid) {
                if (movedOn && Clock::now() >= m_start + m_design->readTime / 2) {
                    m_unchecked.push_back(unfinished({refOf(body.key())}, "No time was left to check " + body.name));
                    ++m_waiting;
                    continue;
                }
                valid = geometry::isValidSolid(body.shape);
                movedOn = true;
            }
            ++m_checked.bodies;
            if (!*valid) {
                invalid.push_back(problem(body, "The body isn't a valid closed solid"));
            }
        }
        return invalid;
    }

    Json overlaps()
    {
        Json found = Json::array();
        bool movedOn = false;
        for (const Pair& pair : closePairs(*m_design->session)) {
            const std::vector<std::string> refs{refOf(pair.a->key()), refOf(pair.b->key())};
            const std::string names = pair.a->name + " and " + pair.b->name;
            Memo::OfPair& memo = m_design->memo->of(*pair.a, *pair.b);
            if (!memo.isDone() && !(movedOn && Clock::now() >= end())) {
                compare(pair, names, memo, movedOn ? end() : Clock::time_point::max());
                movedOn = true;
            }
            if (!memo.isDone()) {
                m_unchecked.push_back(unfinished(refs, "No time was left to compare " + names));
                ++m_waiting;
            } else if (!memo.overlap) {
                ++m_checked.pairsGivenUp;
                m_unchecked.push_back(unfinished(refs, memo.problem));
            } else if (memo.overlap->volume > kNoOverlap) {
                found.push_back({{"a", refs.front()},
                                 {"b", refs.back()},
                                 {"volume", number(memo.overlap->volume)},
                                 {"min", triple(memo.overlap->box.CornerMin())},
                                 {"max", triple(memo.overlap->box.CornerMax())}});
            }
        }
        return found;
    }

    const Checked& checked() const { return m_checked; }
    int waiting() const { return m_waiting; }

    Json unchecked()
    {
        if (m_unchecked.size() > kMostUnchecked) {
            const std::size_t left = m_unchecked.size() - kMostUnchecked;
            m_unchecked.resize(kMostUnchecked);
            m_unchecked.push_back(
                unfinished({}, "And " + std::to_string(left) + " more. " +
                                   (m_waiting > 0 ? std::to_string(m_waiting) + " wait for another call"
                                                  : "Another call won't change that")));
        }
        return m_unchecked;
    }

private:
    static Json problem(const core::Body& body, const char* message)
    {
        return {{"ref", refOf(body.key())}, {"name", body.name}, {"message", message}};
    }

    Clock::time_point end() const { return m_start + m_design->readTime; }

    void compare(const Pair& pair, const std::string& names, Memo::OfPair& memo, Clock::time_point end) const
    {
        const Clock::time_point pairEnd = Clock::now() + m_design->pairTime;
        std::atomic<bool> tooLong = false;
        std::atomic<bool> noTimeLeft = false;
        try {
            memo.overlap = geometry::overlapOf(pair.a->shape, pair.b->shape, [&] {
                const Clock::time_point now = Clock::now();
                tooLong = tooLong || now >= pairEnd;
                noTimeLeft = noTimeLeft || now >= end;
                return tooLong || noTimeLeft;
            });
        } catch (const std::exception& error) {
            if (tooLong) {
                memo.problem = "Comparing " + names + " takes too long";
            } else if (!noTimeLeft) {
                memo.problem = "Comparing " + names + " failed: " + error.what();
            }
        }
    }

    const OpenDesign* m_design;
    Clock::time_point m_start;
    std::vector<Json> m_unchecked;
    Checked m_checked;
    int m_waiting = 0;
};

Json problemsWith(const OpenDesign& design, core::FeatureHealth health)
{
    Json listed = Json::array();
    const auto& all = design.session->model().status;
    for (const core::Feature& feature : design.session->document().features()) {
        const auto status = all.find(feature.id);
        if (status != all.end() && status->second.health == health) {
            listed.push_back(
                {{"ref", featureRef(feature.id)}, {"name", feature.name}, {"message", status->second.message}});
        }
    }
    return listed;
}

std::ptrdiff_t countOf(const OpenDesign& design, core::FeatureHealth health)
{
    return std::ranges::count_if(design.session->model().status,
                                 [health](const auto& entry) { return entry.second.health == health; });
}

} // namespace

Json checkDesign(const OpenDesign& design, const Json&)
{
    Json failed = problemsWith(design, core::FeatureHealth::Failed);
    Json warnings = problemsWith(design, core::FeatureHealth::Warning);
    Check check(design);
    Json invalid = check.invalidBodies();
    Json overlaps = check.overlaps();
    Json unchecked = check.unchecked();
    const std::ptrdiff_t rolledBack = countOf(design, core::FeatureHealth::RolledBack);
    const bool ok = failed.empty() && warnings.empty() && invalid.empty() && overlaps.empty() && unchecked.empty() &&
                    rolledBack == 0;
    return {{"ok", ok},
            {"waiting", check.waiting()},
            {"checked",
             {{"bodies", check.checked().bodies},
              {"surface_bodies", check.checked().surfaceBodies},
              {"hidden_bodies", check.checked().hiddenBodies},
              {"rolled_back_features", rolledBack},
              {"suppressed_features", countOf(design, core::FeatureHealth::Suppressed)},
              {"pairs_given_up", check.checked().pairsGivenUp}}},
            {"failed", std::move(failed)},
            {"warnings", std::move(warnings)},
            {"invalid_bodies", std::move(invalid)},
            {"overlaps", std::move(overlaps)},
            {"unchecked", std::move(unchecked)}};
}

} // namespace kalve137::app::agent
