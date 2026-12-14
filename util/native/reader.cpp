// 复用提取阶段的原文和字段偏移；导出只消费内存中的最终DBU坐标。
#include "cached_extract.cpp"
#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C"
#endif
static std::string error_message;
// 输入四个原始文件和紧凑数组目录；返回保留原DEF原文/字段偏移的句柄。
EXPORT void *read_design(const char *tech, const char *cells, const char *def,
                         const char *constraints, const char *directory) {
    try {
        const char *arguments[] = {nullptr, tech, cells, def, constraints, directory};
        return extract_retained(arguments);
    } catch (const std::exception &error) {
        error_message = error.what();
        return nullptr;
    }
}
// pose是连续int64[N,3]：x、y为DBU，朝向编号为N/FS/FN/S/E/FE/W/FW。
// 所有非放置字段沿用原文字节；不再次读取DEF、不重建名字索引。
EXPORT int write_design(void *handle, const int64_t *pose, const char *path) {
    try {
        const auto &source = *static_cast<RetainedDef *>(handle);
        std::ofstream output(path, std::ios::binary);
        if (!output)
            throw std::runtime_error("Cannot open output DEF");
        const char *orientations[] = {"N", "FS", "FN", "S", "E", "FE", "W", "FW"};
        std::string buffer;
        buffer.reserve(1024 * 1024);
        size_t copied_until = 0;
        for (size_t cell = 0; cell < source.fields.size(); ++cell) {
            const auto &field = source.fields[cell];
            buffer.append(source.text.data() + copied_until, field[0] - copied_until);
            buffer += "+ PLACED ( ";
            buffer += std::to_string(pose[3 * cell]);
            buffer += ' ';
            buffer += std::to_string(pose[3 * cell + 1]);
            buffer += " ) ";
            buffer += orientations[pose[3 * cell + 2]];
            copied_until = field[1];
            if (buffer.size() >= 1024 * 1024) {
                output.write(buffer.data(), buffer.size());
                buffer.clear();
            }
        }
        output.write(buffer.data(), buffer.size());
        output.write(source.text.data() + copied_until, source.text.size() - copied_until);
        output.close();
        if (!output)
            throw std::runtime_error("Cannot write output DEF");
        return 0;
    } catch (const std::exception &error) {
        error_message = error.what();
        return 1;
    }
}
// 完成当前案例或发生异常后释放；后续案例不累计原始DEF内存。
EXPORT void release_design(void *handle) {
    delete static_cast<RetainedDef *>(handle);
}
EXPORT const char *last_error() {
    return error_message.c_str();
}
// 只读视图的生命期跟随保留DEF的句柄，无须重新读文件。
EXPORT const void *cached_data(void *handle, int kind, size_t *size) {
    const auto &d = *static_cast<RetainedDef *>(handle);
    if (kind == 0) { *size = d.pins.size(); return d.pins.data(); }
    if (kind == 1) { *size = d.fixed.size(); return d.fixed.data(); }
    if (kind == 3) { *size = d.terminals.size(); return d.terminals.data(); }
    *size = d.symmetry.size();
    return d.symmetry.data();
}
