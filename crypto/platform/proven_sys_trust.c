/* SPDX-License-Identifier: MIT */
#include "proven_sys_trust.h"

#if defined(_WIN32)

#include <windows.h>
#include <wincrypt.h>

int proven_sys_trust_enumerate(proven_sys_trust_visit_fn visit, void *ctx) {
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return 0;
    PCCERT_CONTEXT cert = NULL;
    while ((cert = CertEnumCertificatesInStore(store, cert)) != NULL) {
        if ((cert->dwCertEncodingType & X509_ASN_ENCODING) == 0) continue;
        if (!visit(ctx, cert->pbCertEncoded, (size_t)cert->cbCertEncoded)) {
            CertFreeCertificateContext(cert);
            break;
        }
    }
    CertCloseStore(store, 0);
    return 1;
}

const char *proven_sys_trust_bundle_path(size_t index) {
    (void)index;
    return NULL;
}

#else

int proven_sys_trust_enumerate(proven_sys_trust_visit_fn visit, void *ctx) {
    (void)visit; (void)ctx;
    return -1;
}

const char *proven_sys_trust_bundle_path(size_t index) {
    /* Debian and Ubuntu, Arch and Gentoo; Fedora and RHEL; openSUSE; the BSDs, macOS and
     * Alpine; FreeBSD's port; NetBSD. */
    static const char *const paths[] = {
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
        "/etc/ssl/ca-bundle.pem",
        "/etc/ssl/cert.pem",
        "/usr/local/share/certs/ca-root-nss.crt",
        "/etc/openssl/certs/ca-certificates.crt",
    };
    return index < sizeof paths / sizeof paths[0] ? paths[index] : NULL;
}

#endif

#include <stdio.h>

proven_result_mem_mut_t proven_sys_trust_read(proven_allocator_t alloc, const char *path, size_t limit) {
    proven_result_mem_mut_t r = { .err = PROVEN_ERR_NOT_FOUND };
    FILE *file = fopen(path, "rb");
    if (!file) return r;
    size_t used = 0, cap = 0;
    proven_byte_t *data = NULL;
    for (;;) {
        /* Probe before growing, including at the hard limit. No file size assumption. */
        int first = fgetc(file);
        if (first == EOF) {
            r.err = ferror(file) ? PROVEN_ERR_IO : PROVEN_OK;
            break;
        }
        if (used == limit) {
            r.err = PROVEN_ERR_OUT_OF_BOUNDS;
            break;
        }
        if (used == cap) {
            size_t next = cap ? (cap > limit / 2 ? limit : cap * 2) : (limit < 4096 ? limit : 4096);
            proven_result_mem_mut_t block = data
                ? alloc.realloc_fn(alloc.ctx, data, cap, next, 1)
                : alloc.alloc_fn(alloc.ctx, next, 1);
            if (block.err) { r.err = block.err; break; }
            data = block.value.ptr;
            cap = next;
        }
        data[used++] = (proven_byte_t)first;
        if (used < cap) used += fread(data + used, 1, cap - used, file);
        if (ferror(file)) { r.err = PROVEN_ERR_IO; break; }
    }
    if (fclose(file) && !r.err) r.err = PROVEN_ERR_IO;
    if (!r.err) r.value = (proven_mem_mut_t){ .ptr = data, .size = used };
    else if (data) alloc.free_fn(alloc.ctx, data);
    return r;
}
