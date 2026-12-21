// Print to the terminal and to a Markdown file.
#pragma once
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace geoedge {

// Print to the terminal and to a Markdown file.
class Report {
public:
    explicit Report(const std::string& path) : f_(std::fopen(path.c_str(), "w")) {
        if (!f_) std::fprintf(stderr, "note: cannot write %s (run from the project folder)\n", path.c_str());
    }
    ~Report() {
        if (f_) std::fclose(f_);
    }
    Report(const Report&) = delete;
    Report& operator=(const Report&) = delete;

#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    void line(const char* fmt, ...) {
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        std::puts(buf);
        if (f_) std::fprintf(f_, "%s\n", buf);
    }

private:
    std::FILE* f_;
};

inline double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

}  // namespace geoedge
