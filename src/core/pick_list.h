// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <utility>
#include <vector>

namespace kalve137::core {

template <typename Pick>
class PickList {
public:
    PickList() = default;
    PickList(std::initializer_list<Pick> picks)
    {
        for (const Pick& pick : picks) {
            add(pick);
        }
    }

    static PickList withoutNumbers(std::vector<Pick> picks)
    {
        PickList list;
        list.m_held.items = std::move(picks);
        if (list.size() == 1) {
            list.setNumbers({0});
        }
        return list;
    }

    const std::vector<Pick>& items() const { return m_held.items; }
    std::size_t size() const { return m_held.items.size(); }
    bool empty() const { return m_held.items.empty(); }
    const Pick& front() const { return m_held.items.front(); }
    auto begin() const { return m_held.items.begin(); }
    auto end() const { return m_held.items.end(); }
    auto begin() { return m_held.items.begin(); }
    auto end() { return m_held.items.end(); }

    bool numbered() const { return m_held.numbers.size() == m_held.items.size(); }
    const std::vector<int>& numbers() const { return m_held.numbers; }
    int next() const { return std::max(m_next, static_cast<int>(size())); }
    int afterHighest() const { return m_held.numbers.empty() ? 0 : *std::ranges::max_element(m_held.numbers) + 1; }

    void setNumbers(std::vector<int> numbers)
    {
        m_held.numbers = std::move(numbers);
        raiseNext(afterHighest());
    }
    void raiseNext(int next) { m_next = std::max(m_next, next); }
    void forgetUnusedNumbers() { m_next = afterHighest(); }

    std::vector<int> numbersByPlace(const std::vector<bool>& hasPlace) const
    {
        if (numbered()) {
            return m_held.numbers;
        }
        std::vector<int> numbers(size());
        int number = 0;
        for (const bool placed : {true, false}) {
            for (std::size_t i = 0; i < numbers.size(); ++i) {
                if (hasPlace[i] == placed) {
                    numbers[i] = number++;
                }
            }
        }
        return numbers;
    }

    void add(Pick pick)
    {
        if (numbered()) {
            m_held.numbers.push_back(m_next++);
        }
        m_held.items.push_back(std::move(pick));
    }

    void eraseAt(std::size_t index)
    {
        if (numbered()) {
            m_held.moveTo(m_removed, index);
            return;
        }
        m_next = next();
        m_held.items.erase(m_held.items.begin() + static_cast<std::ptrdiff_t>(index));
    }

    const std::vector<Pick>& removed() const { return m_removed.items; }
    void bringBack(std::size_t index) { m_removed.moveTo(m_held, index); }

    template <typename IsSame>
    void toggle(Pick pick, const IsSame& isSame)
    {
        if (const auto held = std::ranges::find_if(m_held.items, isSame); held != m_held.items.end()) {
            eraseAt(static_cast<std::size_t>(held - m_held.items.begin()));
        } else if (const auto gone = std::ranges::find_if(m_removed.items, isSame); gone != m_removed.items.end()) {
            bringBack(static_cast<std::size_t>(gone - m_removed.items.begin()));
        } else {
            add(std::move(pick));
        }
    }

    void clear()
    {
        while (!empty()) {
            eraseAt(size() - 1);
        }
    }

    void changeSketch(int from, int to)
    {
        clear();
        m_elsewhere[from] = std::exchange(m_removed, std::exchange(m_elsewhere[to], {}));
    }

private:
    struct Entries {
        std::vector<Pick> items;
        std::vector<int> numbers;

        void moveTo(Entries& other, std::size_t index)
        {
            const auto at = static_cast<std::ptrdiff_t>(index);
            other.items.push_back(std::move(items[index]));
            other.numbers.push_back(numbers[index]);
            items.erase(items.begin() + at);
            numbers.erase(numbers.begin() + at);
        }
    };

    Entries m_held;
    Entries m_removed;
    std::map<int, Entries> m_elsewhere;
    int m_next = 0;
};

} // namespace kalve137::core
