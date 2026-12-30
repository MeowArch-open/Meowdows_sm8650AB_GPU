#pragma once
// Included in g267, in the same translation unit as accessPte(). The adapter
// lock protects the ledger. Only valid on a detached subtree after TLBI.
// Normal, noncached PTE memory. No MMIO, PFN cache or permission shortcut.
static bool changeAccess(volatile Page *leaf, const U *pfns, U count, bool write) {
    if (!count || !leaf || !pfns) return false;
    // Read the entire old range before changing ANY descriptor. Accumulate
    // independent mismatches so the CPU can overlap consecutive reads.
    Page mismatch=0;
    U j=0;
    for (;count-j>=8;j+=8) {
        Page prior[8];
        for (U k=0;k<8;k++) prior[k]=leaf[j+k];
        for (U k=0;k<8;k++) {
            const U p=pfns[j+k];
            mismatch |= (prior[k]^accessPte(p,!write)) | Page(!p);
        }
    }
    for (;j<count;j++) {
        const U p=pfns[j];
        mismatch |= (leaf[j]^accessPte(p,!write)) | Page(!p);
    }
    if (mismatch) return false;
    for (j=0;j<count;j++) leaf[j]=accessPte(pfns[j],write);
    return true;
}
