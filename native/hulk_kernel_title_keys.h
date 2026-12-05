#pragma once
#include "hulk_kernel_data_registry.h"
#include "../third_party/xboxxberecomp/kernel/crypto.h"
#include <array>
#include <stdexcept>
namespace hulkpocket {
// XboxSignatureKey (325) and XboxAlternateSignatureKeys (354) for the running
// title. XAPI's XCalculateSignatureBegin reads them to sign and verify saves;
// unbound, they sat on a deliberately unmapped guard page and the title's
// save drive thread faulted at 0x0F145000 = guard base + 325 pages on every
// save and every boot with a save present (RP6 d70d99d..e30b7b4).
//
// A retail kernel derives them from the title's own certificate as
// HMAC-SHA1(XboxCertificateKey, certificate key)[0..16] (Cxbx-Reloaded
// CxbxKrnl.cpp, facts only). XboxCertificateKey is console/kernel secret
// material and is never embedded here. HulkPocket uses the same derivation
// with a fixed, public local key instead, so saves are signed and verified
// consistently on HulkPocket but are not interchangeable with a retail Xbox.
// XboxHDKey (323, per console) stays unbound: a read of it still faults on
// its own guard page and names itself in the fault note.
inline constexpr std::array<uint8_t,16> kHulkPocketLocalCertificateKey{
    'H','u','l','k','P','o','c','k','e','t',' ','l','o','c','a','l'};
// XBE certificate (Cxbx-Reloaded Xbe.h layout): +0x000 size, +0x0C0
// signature key, +0x0D0 sixteen alternate signature keys (ends at +0x1D0).
inline constexpr uint32_t kCertificateSignatureKey=0xC0,kCertificateAlternateKeys=0xD0,kCertificateMinimum=0x1D0;
inline void RegisterTitleSignatureKeys(XboxGuestAddressSpace& mem,HulkKernelDataRegistry& registry,
                                       uint32_t base,uint32_t image_base){
    if(base%4||!mem.IsCommitted(base,16+16*16)||!mem.IsCommitted(image_base+0x118,4))
        throw std::invalid_argument("Invalid title key storage or image header");
    const uint32_t cert=mem.Read32(image_base+0x118);
    if(!cert||!mem.IsCommitted(cert,kCertificateMinimum)||mem.Read32(cert)<kCertificateMinimum)
        throw std::invalid_argument("XBE certificate lacks signature keys");
    auto derive=[&](uint32_t key_address,uint32_t out){
        std::array<uint8_t,16> key{};mem.Read(key_address,key.data(),key.size());
        std::array<uint8_t,20> digest{};
        crypto::Hmac(kHulkPocketLocalCertificateKey.data(),kHulkPocketLocalCertificateKey.size(),
                     key.data(),key.size(),nullptr,0,digest.data());
        mem.Write(out,digest.data(),16);
    };
    auto staged=registry;
    staged.Register(325,base,16,mem);
    staged.Register(354,base+16,16*16,mem);
    derive(cert+kCertificateSignatureKey,base);
    for(uint32_t i=0;i<16;++i)derive(cert+kCertificateAlternateKeys+16*i,base+16+16*i);
    registry=staged;
}
}
