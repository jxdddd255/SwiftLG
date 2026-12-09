// 多行通道生成：按起始行、高度和原区间顺序输出，保持模型训练时的编号。
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#ifdef _WIN32
#define EXPORT_FUNCTION extern "C" __declspec(dllexport)
#else
#define EXPORT_FUNCTION extern "C"
#endif

using Integer = int32_t;

struct Span {
    Integer region;
    Integer left;
    Integer right;
    std::array<Integer, 4> resources;
};

// 输入：strips[S,3]、row_pointer[R+1]及行数。
// 输出：调用方提供的int32[10S,9]缓冲；返回写入的通道数量。
// 半开区间的有序交集使用双指针；每个通道保留其实际占用的物理行资源。
EXPORT_FUNCTION int64_t build_channels(const Integer *strips, const Integer *row_pointer, Integer rows,
                                       Integer *output) {
    int64_t channel_count = 0;
    for (Integer row = 0; row < rows; ++row) {
        std::vector<Span> spans;
        for (Integer index = row_pointer[row]; index < row_pointer[row + 1]; ++index) {
            spans.push_back(
                {strips[3 * index], strips[3 * index + 1], strips[3 * index + 2], {index, -1, -1, -1}});
        }

        for (Integer height = 1; height <= std::min(Integer(4), rows - row); ++height) {
            for (const Span &span : spans) {
                Integer *destination = output + 9 * channel_count;
                destination[0] = row;
                destination[1] = height;
                destination[2] = span.region;
                destination[3] = span.left;
                destination[4] = span.right;
                for (Integer offset = 0; offset < 4; ++offset) {
                    destination[5 + offset] = span.resources[offset];
                }
                ++channel_count;
            }
            if (height == 4 || row + height >= rows) {
                break;
            }

            std::vector<Span> intersections;
            size_t current = 0;
            Integer next = row_pointer[row + height];
            Integer next_end = row_pointer[row + height + 1];
            while (current < spans.size() && next < next_end) {
                const Span &span = spans[current];
                Integer next_region = strips[3 * next];
                Integer next_left = strips[3 * next + 1];
                Integer next_right = strips[3 * next + 2];
                if (span.region < next_region) {
                    ++current;
                    continue;
                }
                if (span.region > next_region) {
                    ++next;
                    continue;
                }
                Integer left = std::max(span.left, next_left);
                Integer right = std::min(span.right, next_right);
                if (left < right) {
                    Span intersection = span;
                    intersection.left = left;
                    intersection.right = right;
                    intersection.resources[height] = next;
                    intersections.push_back(intersection);
                }
                if (span.right < next_right) {
                    ++current;
                } else {
                    ++next;
                }
            }
            spans = std::move(intersections);
        }
    }
    return channel_count;
}
