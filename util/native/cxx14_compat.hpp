#pragma once
#include <algorithm>
template<class T> const T &clamp_value(const T &value, const T &low, const T &high) {
    return value < low ? low : high < value ? high : value;
}
