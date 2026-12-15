#include "signal.hpp"
#include <iostream>
int main() {
    for (int i = 0; i < 8; i++)
        if (category(i & 4, i & 2, i & 1) != (i >= 4 ? 0 : i >= 2 ? 1 : i ? 2 : -1))
            return 1;
    for (int d : {-1, 1}) {
        Queue q(48000, 30);
        float data[481] = {};
        for (int i = 0; i < 60000; i++) {
            Frame out[480]{};
            q.push(data, data, 480 + (i % 10 == 0 ? d : 0), 1);
            int ms = q.mix(out, 480);
            if (i > 1000 && (ms < 15 || ms > 30))
                return 2;
        }
        if (q.underruns || q.skips)
            return 3;
        std::cout << "600s drift " << d * 208 << " ppm ok\n";
    }
    Queue q(48000, 60);
    std::vector<float> l(100000, 1), r(100000, -1);
    Frame o[32]{};
    q.push(l.data(), r.data(), 1000, .5);
    q.mix(o, 32);
    if (o[0].l != 0)
        return 4;
    Frame tail[2880]{};
    q.mix(tail, 2880);
    if (tail[2600].l != .5 || q.count)
        return 6;
    q.push(l.data(), r.data(), 100000, .5);
    q.mix(o, 32);
    if (!q.skips || o[0].l != .5 || o[0].r != -.5)
        return 5;
}
