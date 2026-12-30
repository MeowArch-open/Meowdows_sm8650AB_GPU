#pragma once
namespace zorn::g271 {
// Same single consumer and 1.5 ms independent-layer gather window as G270.
// A late timer must not add a further polling period if the window closed
// while the worker was handling a job. No polling loop, one retry per flip.
struct Window {
    using U=unsigned;
    using Tick=unsigned long long;
    static constexpr U gather=15000;
    Tick tried;
    U capped,again,ordinary,invalid;
    U early,late,over2ms,over4ms;
    Tick excess;
    U plan(Tick confirmed,Tick now,U wait) {
        if (!confirmed || now<confirmed || !wait) {++invalid;return wait;}
        const Tick age=now-confirmed;
        if (age>=gather) {
            if (tried!=confirmed) {tried=confirmed;++again;return 0;}
        } else if (age+wait>gather) {
            ++capped;
            const U left=gather-U(age);
            return left<1000 && wait>1000 ? 1000 : (left<1000 ? wait : left);
        }
        ++ordinary;
        return wait;
    }
    void promoted(Tick confirmed,Tick now) {
        if(!confirmed || now<confirmed)return;
        const Tick age=now-confirmed;
        if (age<gather) {++early;return;}
        ++late;over2ms+=age>=20000;over4ms+=age>=40000;
        excess+=age-gather;
    }
};
static_assert(sizeof(Window)==48);
}
