// Both DXGI lists share the same ordered GPU-copy path as D3D resources.
// Validate before the void DDI so a rejected blit cannot poison a later draw.
template<class Request>
HRESULT blit(const Request &r, Texture &src, U left, U top, U right, U bottom) {
    auto c = reinterpret_cast<Client *>(r.hDevice);
    auto dst = resource(c, r.hDstResource);
    if (!dst || dst == &src || dst->allocation == src.allocation || dst->readOnly ||
        src.mapped || dst->mapped || r.DstSubresource || r.SrcSubresource ||
        right <= left || right > src.width || bottom <= top || bottom > src.height ||
        r.DstRight <= r.DstLeft || r.DstRight > dst->width ||
        r.DstBottom <= r.DstTop || r.DstBottom > dst->height)
        return E_INVALIDARG;
    if ((r.Flags.Value & ~8u) || U(r.Rotate) > 1 || src.bytes || dst->bytes ||
        src.levels != 1 || dst->levels != 1 || src.width > 8192 || src.height > 8192 ||
        dst->width > 8192 || dst->height > 8192 || src.format != dst->format ||
        !linearSurface(src.format) || right - left != r.DstRight - r.DstLeft ||
        bottom - top != r.DstBottom - r.DstTop)
        return DXGI_ERROR_UNSUPPORTED;
    D3D10_DDI_BOX box{int(left), int(top), 0, int(right), int(bottom), 1};
    D3D11DDI_DEVICEFUNCS ops{};
    registerTransfers(ops);
    ops.pfnResourceCopyRegion({c}, {dst}, 0, r.DstLeft, r.DstTop, 0, {&src}, 0, &box);
    return drain(c->s) ? S_OK : c->s.status;
}
