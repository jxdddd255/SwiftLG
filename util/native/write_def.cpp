// 单次扫描DEF：只替换给定可移动单元的PLACED位置和朝向，保留其余字节。
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

struct Token {
    size_t begin;
    size_t end;
};

// 返回下一个词及其原文偏移；括号、加号和分号作为独立词。
// 这里的分词用于定位实际DEF字段，不进行另一遍格式/合法性审计。
Token next_token(const std::string &text, size_t &cursor) {
    while (cursor < text.size()) {
        unsigned char character = text[cursor];
        if (character <= 32) {
            ++cursor;
        } else if (character == '#') {
            while (cursor < text.size() && text[cursor] != '\n') {
                ++cursor;
            }
        } else {
            break;
        }
    }
    size_t begin = cursor;
    if (cursor == text.size()) {
        return {begin, cursor};
    }
    if (text[cursor] == '"') {
        ++cursor;
        while (cursor < text.size()) {
            if (text[cursor] == '\\' && cursor + 1 < text.size()) {
                cursor += 2;
            } else if (text[cursor++] == '"') {
                break;
            }
        }
    } else if (text[cursor] == '(' || text[cursor] == ')' || text[cursor] == '+' || text[cursor] == ';') {
        ++cursor;
    } else {
        while (cursor < text.size()) {
            char character = text[cursor];
            if (static_cast<unsigned char>(character) <= 32 || character == '(' || character == ')' ||
                character == '+' || character == ';') {
                break;
            }
            ++cursor;
        }
    }
    return {begin, cursor};
}

bool is_word(const std::string &text, Token token, const char *word) {
    return text.compare(token.begin, token.end - token.begin, word) == 0;
}

// 输入内部生成的int64[N,3] NPY，输出连续姿态数组；保留实际文件读取失败错误。
std::vector<int64_t> read_pose(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Cannot open pose file: " + path);
    }
    char prefix[10];
    file.read(prefix, 10);
    unsigned length = static_cast<unsigned char>(prefix[8]) + 256 * static_cast<unsigned char>(prefix[9]);
    file.seekg(length, std::ios::cur);
    auto start = file.tellg();
    file.seekg(0, std::ios::end);
    size_t bytes = static_cast<size_t>(file.tellg() - start);
    file.seekg(start);
    std::vector<int64_t> result(bytes / sizeof(int64_t));
    file.read(reinterpret_cast<char *>(result.data()), bytes);
    if (!file) {
        throw std::runtime_error("Cannot read pose file: " + path);
    }
    return result;
}

// 输入：原始DEF、按数组编号排列的名字、最终DBU姿态、输出DEF。
// 输出：完整DEF；不调用指标计算、独立检查、修复或中间暂停逻辑。
int main(int argc, char **argv) {
    try {
        std::ifstream source(argv[1], std::ios::binary);
        if (!source) {
            throw std::runtime_error("Cannot open source DEF");
        }
        std::string text((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
        std::ifstream names_file(argv[2]);
        if (!names_file) {
            throw std::runtime_error("Cannot open movable cell names");
        }
        std::unordered_map<std::string, size_t> indices;
        std::string name;
        while (std::getline(names_file, name)) {
            size_t cell_index = indices.size();
            indices.emplace(name, cell_index);
        }
        std::vector<int64_t> pose = read_pose(argv[3]);
        const char *orientations[] = {"N", "FS", "FN", "S", "E", "FE", "W", "FW"};
        std::ofstream output(argv[4], std::ios::binary);
        if (!output) {
            throw std::runtime_error("Cannot open output DEF");
        }

        // 找到COMPONENTS段后，每条记录只处理一次。
        size_t cursor = 0;
        Token token = next_token(text, cursor);
        while (!is_word(text, token, "COMPONENTS")) {
            token = next_token(text, cursor);
        }
        while (!is_word(text, token, ";")) {
            token = next_token(text, cursor);
        }
        size_t copied_until = 0;
        token = next_token(text, cursor);
        while (!is_word(text, token, "END")) {
            Token name_token = next_token(text, cursor);
            auto found = indices.find(text.substr(name_token.begin, name_token.end - name_token.begin));
            size_t cell = 0;
            if (found != indices.end()) {
                cell = found->second;
            }
            token = next_token(text, cursor);
            while (!is_word(text, token, ";")) {
                if (found != indices.end() && is_word(text, token, "+")) {
                    size_t placement_begin = token.begin;
                    Token property = next_token(text, cursor);
                    if (is_word(text, property, "PLACED")) {
                        // 消费左括号、x、y、右括号、朝向，定位被替换的原文范围。
                        Token last{};
                        for (int field = 0; field < 5; ++field) {
                            last = next_token(text, cursor);
                        }
                        output.write(text.data() + copied_until, placement_begin - copied_until);
                        output << "+ PLACED ( " << pose[3 * cell] << ' ' << pose[3 * cell + 1] << " ) "
                               << orientations[pose[3 * cell + 2]];
                        copied_until = last.end;
                    }
                }
                token = next_token(text, cursor);
            }
            token = next_token(text, cursor);
        }
        output.write(text.data() + copied_until, text.size() - copied_until);
        if (!output) {
            throw std::runtime_error("Cannot write output DEF");
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
