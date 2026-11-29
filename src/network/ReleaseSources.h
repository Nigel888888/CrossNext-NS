#pragma once

namespace release_sources {
// v14: OTA now checks this fork's releases instead of upstream CrossNext.
// For a device to find an update, the target repo must publish a PUBLIC
// release whose asset is named CROSSPOINT_RELEASE_ASSET (CrossNext-X4PRO-OTA.bin).
// Private/draft releases are invisible to the unauthenticated GitHub API the
// device uses, so publishing the OTA asset is a deliberate, separate decision.
constexpr const char* const kUrls[] = {
    "https://api.github.com/repos/Nigel888888/CrossNext-NS/releases/latest",
};
constexpr int kCount = static_cast<int>(sizeof(kUrls) / sizeof(kUrls[0]));
}  // namespace release_sources
