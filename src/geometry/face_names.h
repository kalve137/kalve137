// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <NCollection_List.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_TShape.hxx>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

class BRepTools_History;

namespace kalve137::geometry {

class FaceNames;

struct NamedShape {
    TopoDS_Shape shape;
    const FaceNames* names = nullptr;
};

class FaceNames {
public:
    bool empty() const { return m_names.empty(); }
    std::size_t size() const { return m_names.size(); }

    void add(const TopoDS_Shape& face, const std::string& name);
    const std::vector<std::string>* find(const TopoDS_Shape& face) const;
    std::string primary(const TopoDS_Shape& face) const;
    bool holdsAnyOf(const std::vector<std::string>& names) const;

    template <typename Visit>
    void forEach(Visit&& visit) const
    {
        for (const auto& [face, names] : m_names) {
            std::ranges::for_each(names, visit);
        }
    }

    static FaceNames followed(const std::vector<NamedShape>& inputs, const BRepTools_History& history,
                              const std::string& prefix = {});
    FaceNames marked(const std::string& mark) const;
    void prune(const TopoDS_Shape& shape);
    enum class Rest { Alike, Counted };
    void nameRest(const TopoDS_Shape& shape, const std::string& prefix, Rest rest = Rest::Alike);

    std::vector<std::string> edgeNames(const TopoDS_Shape& shape, const TopoDS_Edge& edge) const;
    std::vector<std::string> namesAround(const NCollection_List<TopoDS_Shape>& faces) const;

private:
    struct ByAddress {
        bool operator()(const Handle(TopoDS_TShape)& a, const Handle(TopoDS_TShape)& b) const
        {
            return a.get() < b.get();
        }
    };
    using Map = std::map<Handle(TopoDS_TShape), std::vector<std::string>, ByAddress>;

    static void append(Map& map, const TopoDS_Shape& face, const std::string& name);

    Map m_names;
};

} // namespace kalve137::geometry
