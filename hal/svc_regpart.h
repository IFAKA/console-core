/* svc_regpart.h - the region part calls (services.h) for a host whose regions are one list each (svc_mem.h, hal_sdl.c):
 * the whole list is the one part, so a save writes it whole (no flash there, no frame to keep short). Included once, after
 * the host's svc_region_begin/put/commit/open. */
#ifndef SVC_REGPART_H
#define SVC_REGPART_H

static bool svc_rp_on;
bool svc_region_span(int w, int rx, int rz, int xz, int *lo, int *hi, int *bytes) { (void)w; (void)rx; (void)rz; (void)xz; *lo = 0; *hi = 1024; *bytes = 0; return true; }
bool svc_region_open_at(int w, int rx, int rz, int xz) { (void)xz; return svc_region_open(w, rx, rz); }       /* (the caller skips columns below xz) */
bool svc_region_part_begin(int w, int rx, int rz, int lo)
{
    if (lo != 0 || !svc_region_begin(w, rx, rz)) return false;
    svc_rp_on = true;
    return true;
}
int svc_region_part_put(const svc_change_t *c, int n)
{
    if (!svc_rp_on) return -1;
    if (!svc_region_put(c, n)) { svc_rp_on = false; return -1; }
    return 1;
}
bool svc_region_part_commit(int hi)
{
    if (!svc_rp_on) return false;
    svc_rp_on = false;
    return hi == 1024 && svc_region_commit();
}

#endif
