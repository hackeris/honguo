// SPDX-License-Identifier: GPL-3.0-or-later
#include "stack_target.h"
#include <cassert>
#include <cstdio>
#include <unordered_map>

using namespace honguo::stack_target;

int main()
{
    constexpr unsigned long long handler = 1ull << (SIGPWR - 1);
    std::unordered_map<int, Status> tree{
        {20, {101, 20, 10, handler}}, {31, {101, 31, 20, handler}},
        {32, {101, 32, 31, handler}}, {33, {101, 33, 32, handler}},
        {40, {101, 40, 10, handler}}, {50, {101, 50, 1, handler}}};
    auto read = [&](pid_t pid, Status& out) {
        auto it = tree.find(pid);
        if (it == tree.end()) return ESRCH;
        out = it->second;
        return 0;
    };
    for (int pid : {20, 31, 32, 33}) assert(check(pid, 20, 101, read) == 0);
    assert(check(40, 20, 101, read) == ESRCH);
    assert(check(50, 20, 101, read) == EPERM);
    assert(check(33, 20, 102, read) == EPERM);
    tree[32].owner = 102;
    assert(check(33, 20, 101, read) == EPERM);
    tree[32].owner = 101;
    tree[31].parent = 32;
    assert(check(33, 20, 101, read) == EPERM);
    tree[31].parent = 20;
    tree[33].caught = 0;
    assert(check(33, 20, 101, read) == EPERM);
    tree[33].caught = handler;
    assert(check(33, 20, 101, [&](pid_t pid, Status& status) {
        int e = read(pid, status);
        if (pid == 20) tree[33].parent = 50;
        return e;
    }) == EPERM);
    tree[33].parent = 32;
    tree[33].leader = 34;
    assert(check(33, 20, 101, read) == EPERM);
    puts("Desktop stack targets: ownership, ancestry, signal handler and reparenting OK");
}
