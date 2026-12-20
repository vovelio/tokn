#undef NDEBUG
#include <cassert>
#include "../src/calibration.h"

int main() {
    using namespace pen;
    Samples s{};
    Mapping m{};
    assert(!m.fit(s));
    for (int i = 0; i < 5; i++) {
        Point p = targets[i];
        s.p[i] = {int16_t(3800 - 10 * p.y), int16_t(100 + 8 * p.x)};
    }
    assert(m.fit(s));
    Point result{};
    assert(m.convert({1800, 900}, result) && near(result, {100, 200}, 0));
    assert(!m.convert({1, 1}, result));
    s.p[4].x += 500;
    assert(!m.fit(s));
    assert(m.convert({1800, 900}, result) && near(result, {100, 200}, 0));
    s.p[4].x -= 500;
    s.p[2] = s.p[1];
    assert(!m.fit(s));
    assert(!contact({1, 0}, 200, 4000, true));
    assert(!contact({300, 300}, 0, 4095, true));
    assert(!contact({300, 300}, 60, 4095, false));
    assert(contact({300, 300}, 60, 4095, true));
    assert(contact({300, 300}, 100, 4095, false));
}
