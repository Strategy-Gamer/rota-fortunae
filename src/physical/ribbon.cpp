#include "ribbon.h"

#include <algorithm>
#include <cmath>

namespace rota::physical {

void Ribbon::emit(const std::vector<float>& xs, const std::vector<float>& zs, const std::vector<float>* levels, const std::vector<float>* widths,
    float width, int kind, float importance) {
    const std::size_t n = xs.size();
    if (n < 2) return;
    const int base_index = static_cast<int>(pos.size() / 3);
    float dist = 0.f;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t a = i == 0 ? 0 : i - 1, b = i + 1 < n ? i + 1 : n - 1;
        float dx = xs[b] - xs[a], dz = zs[b] - zs[a];
        const float l = std::max(1e-4f, std::sqrt(dx * dx + dz * dz));
        dx /= l;
        dz /= l;
        if (i > 0) dist += std::hypot(xs[i] - xs[i - 1], zs[i] - zs[i - 1]);
        const float y = levels ? (*levels)[i] : 0.f;
        const float wv = widths ? (*widths)[i] : width;
        for (int sd = -1; sd <= 1; sd += 2) {
            pos.insert(pos.end(), { xs[i], y, zs[i] });
            side.insert(side.end(), { -dz, dx, static_cast<float>(sd), 0.f });
            data.insert(data.end(), { wv, dist, static_cast<float>(kind), importance });
        }
        if (i + 1 < n) {
            const int v = base_index + static_cast<int>(i) * 2;
            idx.insert(idx.end(), { v, v + 2, v + 1, v + 1, v + 2, v + 3 });
        }
    }
}

}
