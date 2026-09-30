#pragma once

#include <array>
#include <cstddef>

namespace fasticc {

// Common shutdown propagation for every async authority owner. Each owner only
// needs the standard SetClosing/SetWindowAlive pair; arrays are supported so a
// feature cannot silently forget one lane during ViewerApp teardown.
template <typename T>
void CloseAsyncOwner(T& owner) {
    owner.SetClosing(true);
    owner.SetWindowAlive(false);
}

template <typename T, std::size_t N>
void CloseAsyncOwner(std::array<T, N>& owners) {
    for (auto& owner : owners) CloseAsyncOwner(owner);
}

template <typename... Owners>
void CloseAsyncOwners(Owners&... owners) {
    (CloseAsyncOwner(owners), ...);
}

}  // namespace fasticc
