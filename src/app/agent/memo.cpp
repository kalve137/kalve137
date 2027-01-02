// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/memo.h"

namespace kalve137::app::agent {

void Memo::keepOnly(const core::Model& model)
{
    std::map<core::BodyKey, TopoDS_Shape> shapes;
    for (const core::Body& body : model.bodies) {
        shapes.emplace(body.key(), body.shape);
    }
    const auto isNow = [&shapes](const core::BodyKey& key, const TopoDS_Shape& shape) {
        const auto found = shapes.find(key);
        return found != shapes.end() && found->second.IsSame(shape);
    };
    std::erase_if(m_bodies, [&](const auto& entry) { return !isNow(entry.first, entry.second.shape); });
    std::erase_if(m_pairs, [&](const auto& entry) {
        return !isNow(entry.first.first, entry.second.a) || !isNow(entry.first.second, entry.second.b);
    });
}

Memo::OfBody& Memo::of(const core::Body& body)
{
    OfBody& memo = m_bodies[body.key()];
    if (!memo.shape.IsSame(body.shape)) {
        memo = OfBody{.shape = body.shape};
    }
    return memo;
}

Memo::OfPair& Memo::of(const core::Body& a, const core::Body& b)
{
    OfPair& memo = m_pairs[{a.key(), b.key()}];
    if (!memo.a.IsSame(a.shape) || !memo.b.IsSame(b.shape)) {
        memo = {a.shape, b.shape, {}, {}};
    }
    return memo;
}

} // namespace kalve137::app::agent
