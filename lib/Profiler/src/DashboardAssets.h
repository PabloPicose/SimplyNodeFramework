#pragma once
#include <cstddef>

namespace snf::profiler::detail {

/// One file of the web dashboard, embedded at build time (EmbedDashboard.cmake).
struct DashboardAsset {
    const char* path;  ///< URL path, e.g. "/index.html".
    const char* contentType;
    const unsigned char* data;
    std::size_t size;
};

const DashboardAsset* dashboardAssets();
std::size_t dashboardAssetCount();

}  // namespace snf::profiler::detail
