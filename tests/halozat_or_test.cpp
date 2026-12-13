#include <cassert>
#include "../esp32s3_kamerateszt/halozat_or.h"

using namespace halozat;

int main() {
    const Beallitas config{};
    Allapot setup;
    setup.apBe = true;
    assert(lepes(config, setup, {1000, true, false, 0, 0, 0}) == SEMMI);
    assert(lepes(config, setup, {2000, true, true, 500, 0, 0}) == SEMMI);
    assert(lepes(config, setup, {3000, true, true, 2500, 1, 0}) == SEMMI);
    assert(lepes(config, setup, {4000, true, true, 3500, 0, 0}) == AP_KI);

    Allapot broken;
    bool wifi = true;
    bool restarted = false;
    unsigned reconnects = 0;
    for (uint32_t now = 1000; now <= 1100000; now += 1000) {
        const auto action = lepes(config, broken, {now, wifi, false, 0, 0, 0});
        wifi = action != UJRACSATLAKOZAS;
        reconnects += action == UJRACSATLAKOZAS;
        if (action == UJRAINDITAS_HALOZAT) {
            assert(now == 1081000);
            restarted = true;
            break;
        }
    }
    assert(reconnects > 1 && restarted);

    Allapot recovered;
    lepes(config, recovered, {1000, false, false, 0, 0, 0});
    assert(recovered.rossz);
    lepes(config, recovered, {2000, true, false, 0, 0, 0});
    assert(recovered.rossz);
    lepes(config, recovered, {3000, true, true, 2500, 0, 0});
    assert(!recovered.rossz);
}
