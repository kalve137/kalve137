// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/pick_list.h"

#include <gtest/gtest.h>

#include <vector>

using kalve137::core::PickList;

namespace {

void toggle(PickList<int>& list, int pick)
{
    list.toggle(pick, [pick](int other) { return other == pick; });
}

} // namespace

TEST(PickList, NumbersAreNeverGivenTwice)
{
    PickList<int> list{70, 80, 90};
    EXPECT_EQ(list.numbers(), (std::vector<int>{0, 1, 2}));
    list.eraseAt(0);
    list.add(100);
    EXPECT_EQ(list.items(), (std::vector<int>{80, 90, 100}));
    EXPECT_EQ(list.numbers(), (std::vector<int>{1, 2, 3}));
    list.clear();
    list.add(110);
    EXPECT_EQ(list.numbers(), std::vector<int>{4});
}

TEST(PickList, APickThatComesBackHasItsOldNumber)
{
    PickList<int> list{70, 80};
    toggle(list, 70);
    toggle(list, 90);
    EXPECT_EQ(list.numbers(), (std::vector<int>{1, 2}));
    toggle(list, 70);
    EXPECT_EQ(list.items(), (std::vector<int>{80, 90, 70}));
    EXPECT_EQ(list.numbers(), (std::vector<int>{1, 2, 0}));

    list.changeSketch(5, 6);
    toggle(list, 70);
    EXPECT_EQ(list.numbers(), std::vector<int>{3}) << "The same id in another sketch is another pick";
    list.changeSketch(6, 5);
    toggle(list, 70);
    EXPECT_EQ(list.numbers(), std::vector<int>{0});
}

TEST(PickList, AListWithoutNumbersKeepsItsPlacesUntilItIsNumbered)
{
    auto list = PickList<int>::withoutNumbers({70, 80, 90});
    EXPECT_FALSE(list.numbered());
    EXPECT_EQ(list.numbersByPlace({true, true, true}), (std::vector<int>{0, 1, 2}));
    EXPECT_EQ(list.numbersByPlace({false, true, true}), (std::vector<int>{2, 0, 1}));
    list.setNumbers({2, 0, 1});
    list.add(100);
    EXPECT_EQ(list.numbers(), (std::vector<int>{2, 0, 1, 3}));

    auto shrunk = PickList<int>::withoutNumbers({70, 80});
    shrunk.clear();
    shrunk.add(90);
    EXPECT_EQ(shrunk.numbers(), std::vector<int>{2});
}
