#include "draw.h"
#include "backend.h"
namespace zorn::desktop {
void connectDraws(D3D11DDI_DEVICEFUNCS &f, Immediate &im, Pipeline &p, gpu::Backend &backend) {
    p.owner = &backend;
    p.samples = ~0u;
    for (float &v : p.factor)
        v = 1;
    p.compile = [](void *owner, const Source &src, const U *tokens, Module &m, ResourceSlots &) -> HRESULT {
        return static_cast<gpu::Backend *>(owner)->compile(src, tokens, m) ? S_OK : E_FAIL;
    };
    p.release = [](void *owner, U id) { static_cast<gpu::Backend *>(owner)->release(id); };
    p.submit = [](void *owner, const Draw &d) -> HRESULT {
        return static_cast<gpu::Backend *>(owner)->submit(d) ? S_OK : E_FAIL;
    };
    im.pipeline = &p;
    registerResources(f);
    registerTransfers(f);
    registerDraws(f);
}
} // namespace zorn::desktop
