#include "biomenoise.h"

#include "tables/btree18.h"
#include "tables/btree192.h"
#include "tables/btree19.h"
#include "tables/btree20.h"
#include "tables/btree21wd.h"
#include "tables/gtree264.h"
#include "tables/terrain_splines.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <float.h>


//==============================================================================
// Noise
//==============================================================================


void initSurfaceNoise(SurfaceNoise *sn, int dim, uint64_t seed)
{
    uint64_t s;
    setSeed(&s, seed);
    octaveInit(&sn->octmin, &s, sn->oct+0, -15, 16);
    octaveInit(&sn->octmax, &s, sn->oct+16, -15, 16);
    octaveInit(&sn->octmain, &s, sn->oct+32, -7, 8);
    if (dim == DIM_END)
    {
        sn->xzScale = 2.0;
        sn->yScale = 1.0;
        sn->xzFactor = 80;
        sn->yFactor = 160;
    }
    else // DIM_OVERWORLD
    {
        octaveInit(&sn->octsurf, &s, sn->oct+40, -3, 4);
        skipNextN(&s, 262*10);
        octaveInit(&sn->octdepth, &s, sn->oct+44, -15, 16);
        sn->xzScale = 0.9999999814507745;
        sn->yScale = 0.9999999814507745;
        sn->xzFactor = 80;
        sn->yFactor = 160;
    }
}

void initSurfaceNoise118(SurfaceNoise *sn, uint64_t seed)
{
    // The positional random of "minecraft:terrain" (md5 salts, see the climate
    // noises below). Its octaves are created one after the other from this one
    // random: the limit noises 16 octaves (-15..0) each, then the main noise
    // with 8 (-7..0). The first one created is the finest, i.e. oct[0] has
    // the frequency 1, as in octaveInit().
    Xoroshiro xr;
    xSetSeed(&xr, seed);
    uint64_t xlo = xNextLong(&xr);
    uint64_t xhi = xNextLong(&xr);
    xr.lo = xlo ^ 0x1ee555222ef96f14ULL;
    xr.hi = xhi ^ 0xe2bedfdbebe43d33ULL;
    int i;
    for (i = 0; i < 16+16+8; i++)
        xPerlinInit(&sn->oct[i], &xr);
    sn->octmin.octaves = sn->oct;
    sn->octmin.octcnt = 16;
    sn->octmax.octaves = sn->oct + 16;
    sn->octmax.octcnt = 16;
    sn->octmain.octaves = sn->oct + 32;
    sn->octmain.octcnt = 8;
    // "old_blended_noise": xz_scale 0.25, y_scale 0.125, xz_factor 80,
    // y_factor 160 per block, which is 1 and 1 in cell units of 4 by 8 blocks
    sn->xzScale = 1.0;
    sn->yScale = 1.0;
    sn->xzFactor = 80;
    sn->yFactor = 160;
}

void initSurfaceNoiseBeta(SurfaceNoiseBeta *snb, uint64_t seed)
{
    uint64_t s;
    setSeed(&s, seed);

    octaveInitBeta(&snb->octmin, &s, snb->oct+0, 16, 684.412, 0.5, 1.0, 2.0);
    octaveInitBeta(&snb->octmax, &s, snb->oct+16, 16, 684.412, 0.5, 1.0, 2.0);
    octaveInitBeta(&snb->octmain, &s, snb->oct+32, 8, 684.412/80.0, 0.5, 1.0, 2.0);
    skipNextN(&s, 262*8);
    octaveInitBeta(&snb->octcontA, &s, snb->oct+40, 10, 1.121, 0.5, 1.0, 2.0);
    octaveInitBeta(&snb->octcontB, &s, snb->oct+50, 16, 200.0, 0.5, 1.0, 2.0);
}

double sampleSurfaceNoiseBetween(const SurfaceNoise *sn, int x, int y, int z,
    double noiseMin, double noiseMax)
{
    double persist, amp;
    double dx, dy, dz, sy;
    int i;

    double xzScale = 684.412 * sn->xzScale;
    double yScale = 684.412 * sn->yScale;
    double vmin = 0;
    double vmax = 0;

    persist = 1.0 / 32768.0;
    amp = 64.0;

    for (i = 15; i >= 0; i--)
    {
        dx = x * xzScale * persist;
        dz = z * xzScale * persist;
        sy = yScale * persist;
        dy = y * sy;

        vmin += samplePerlin(&sn->octmin.octaves[i], dx, dy, dz, sy, dy) * amp;
        vmax += samplePerlin(&sn->octmax.octaves[i], dx, dy, dz, sy, dy) * amp;
        if (vmin - amp > noiseMax && vmax - amp > noiseMax)
            return noiseMax;
        if (vmin + amp < noiseMin && vmax + amp < noiseMin)
            return noiseMin;

        amp *= 0.5;
        persist *= 2.0;
    }

    double xzStep = xzScale / sn->xzFactor;
    double yStep = yScale / sn->yFactor;
    double vmain = 0.5;

    persist = 1.0 / 128.0;
    amp = 0.05 * 128.0;

    for (i = 7; i >= 0; i--)
    {
        dx = x * xzStep * persist;
        dz = z * xzStep * persist;
        sy = yStep * persist;
        dy = y * sy;

        vmain += samplePerlin(&sn->octmain.octaves[i], dx, dy, dz, sy, dy) * amp;
        if (vmain - amp > 1) return vmax;
        if (vmain + amp < 0) return vmin;

        amp *= 0.5;
        persist *= 2.0;
    }

    return clampedLerp(vmain, vmin, vmax);
}

double sampleSurfaceNoise(const SurfaceNoise *sn, int x, int y, int z)
{
    double xzScale = 684.412 * sn->xzScale;
    double yScale = 684.412 * sn->yScale;
    double xzStep = xzScale / sn->xzFactor;
    double yStep = yScale / sn->yFactor;

    double minNoise = 0;
    double maxNoise = 0;
    double mainNoise = 0;
    double persist = 1.0;
    double contrib = 1.0;
    double dx, dy, dz, sy, ty;
    int i;

    for (i = 0; i < 16; i++)
    {
        dx = maintainPrecision(x * xzScale * persist);
        dy = maintainPrecision(y * yScale  * persist);
        dz = maintainPrecision(z * xzScale * persist);
        sy = yScale * persist;
        ty = y * sy;

        minNoise += samplePerlin(&sn->octmin.octaves[i], dx, dy, dz, sy, ty) * contrib;
        maxNoise += samplePerlin(&sn->octmax.octaves[i], dx, dy, dz, sy, ty) * contrib;

        if (i < 8)
        {
            dx = maintainPrecision(x * xzStep * persist);
            dy = maintainPrecision(y * yStep  * persist);
            dz = maintainPrecision(z * xzStep * persist);
            sy = yStep * persist;
            ty = y * sy;
            mainNoise += samplePerlin(&sn->octmain.octaves[i], dx, dy, dz, sy, ty) * contrib;
        }
        persist *= 0.5;
        contrib *= 2.0;
    }

    return clampedLerp(0.5 + 0.05*mainNoise, minNoise/512.0, maxNoise/512.0);
}

//==============================================================================
// Nether (1.16+) and End (1.9+) Biome Generation
//==============================================================================

void setNetherSeed(NetherNoise *nn, uint64_t seed)
{
    uint64_t s;
    setSeed(&s, seed);
    doublePerlinInit(&nn->temperature, &s, &nn->oct[0], &nn->oct[2], -7, 2);
    setSeed(&s, seed+1);
    doublePerlinInit(&nn->humidity, &s, &nn->oct[4], &nn->oct[6], -7, 2);
}

/* Gets the 3D nether biome at scale 1:4 (for 1.16+).
 */
int getNetherBiome(const NetherNoise *nn, int x, int y, int z, float *ndel)
{
    const float npoints[5][4] = {
        { 0,    0,      0,              nether_wastes       },
        { 0,   -0.5,    0,              soul_sand_valley    },
        { 0.4,  0,      0,              crimson_forest      },
        { 0,    0.5,    0.375*0.375,    warped_forest       },
        {-0.5,  0,      0.175*0.175,    basalt_deltas       },
    };

    y = 0;
    float temp = sampleDoublePerlin(&nn->temperature, x, y, z);
    float humidity = sampleDoublePerlin(&nn->humidity, x, y, z);

    int i, id = 0;
    float dmin = FLT_MAX;
    float dmin2 = FLT_MAX;
    for (i = 0; i < 5; i++)
    {
        float dx = npoints[i][0] - temp;
        float dy = npoints[i][1] - humidity;
        float dsq = dx*dx + dy*dy + npoints[i][2];
        if (dsq < dmin)
        {
            dmin2 = dmin;
            dmin = dsq;
            id = i;
        }
        else if (dsq < dmin2)
            dmin2 = dsq;
    }

    if (ndel)
        *ndel = sqrtf(dmin2) - sqrtf(dmin);

    id = (int) npoints[id][3];
    return id;
}


static void fillRad3D(int *out, int x, int y, int z, int sx, int sy, int sz,
    int id, float rad)
{
    int r, rsq;
    int i, j, k;
    r = (int) (rad);
    if (r <= 0)
        return;
    rsq = (int) floor(rad * rad);

    for (k = -r; k <= r; k++)
    {
        int ak = y+k;
        if (ak < 0 || ak >= sy)
            continue;
        int ksq = k*k;
        int *yout = &out[(int64_t)ak*sx*sz];

        for (j = -r; j <= r; j++)
        {
            int aj = z+j;
            if (aj < 0 || aj >= sz)
                continue;
            int jksq = j*j + ksq;
            for (i = -r; i <= r; i++)
            {
                int ai = x+i;
                if (ai < 0 || ai >= sx)
                    continue;
                int ijksq = i*i + jksq;
                if (ijksq > rsq)
                    continue;

                yout[(int64_t)aj*sx+ai] = id;
            }
        }
    }
}

int mapNether3D(const NetherNoise *nn, int *out, Range r, float confidence)
{
    int64_t i, j, k;
    if (r.sy <= 0)
        r.sy = 1;
    if (r.scale <= 3)
    {
        printf("mapNether3D() invalid scale for this function\n");
        return 1;
    }
    int scale = r.scale / 4;

    memset(out, 0, sizeof(int) * r.sx*r.sy*r.sz);

    // The noisedelta is the distance between the first and second closest
    // biomes within the noise space. Dividing this by the greatest possible
    // gradient (~0.05) gives a minimum diameter of voxels around the sample
    // cell that will have the same biome.
    float invgrad = 1.0 / (confidence * 0.05 * 2) / scale;

    for (k = 0; k < r.sy; k++)
    {
        int *yout = &out[k*r.sx*r.sz];

        for (j = 0; j < r.sz; j++)
        {
            for (i = 0; i < r.sx; i++)
            {
                if (yout[j*r.sx+i])
                    continue;
                //yout[j*w+i] = getNetherBiome(nn, x+i, y+k, z+j, NULL);
                //continue;

                float noisedelta;
                int xi = (r.x+i)*scale;
                int yk = (r.y+k);
                int zj = (r.z+j)*scale;
                int v = getNetherBiome(nn, xi, yk, zj, &noisedelta);
                yout[j*r.sx+i] = v;
                float cellrad = noisedelta * invgrad;
                fillRad3D(out, i, j, k, r.sx, r.sy, r.sz, v, cellrad);
            }
        }
    }
    return 0;
}

int mapNether2D(const NetherNoise *nn, int *out, int x, int z, int w, int h)
{
    Range r = {4, x, z, w, h, 0, 1};
    return mapNether3D(nn, out, r, 1.0);
}

int genNetherScaled(const NetherNoise *nn, int *out, Range r, int mc, uint64_t sha)
{
    if (r.scale <= 0) r.scale = 4;
    if (r.sy == 0) r.sy = 1;

    uint64_t siz = (uint64_t)r.sx*r.sy*r.sz;

    if (mc <= MC_1_15)
    {
        uint64_t i;
        for (i = 0; i < siz; i++)
            out[i] = nether_wastes;
        return 0;
    }

    if (r.scale == 1)
    {
        Range s = getVoronoiSrcRange(r);
        int *src;
        if (siz > 1)
        {   // the source range is large enough that we can try optimizing
            src = out + siz;
            int err = mapNether3D(nn, src, s, 1.0);
            if (err)
                return err;
        }
        else
        {
            src = NULL;
        }

        int i, j, k;
        int *p = out;
        for (k = 0; k < r.sy; k++)
        {
            for (j = 0; j < r.sz; j++)
            {
                for (i = 0; i < r.sx; i++)
                {
                    int x4, z4, y4;
                    voronoiAccess3D(sha, r.x+i, r.y+k, r.z+j, &x4, &y4, &z4);
                    if (src)
                    {
                        x4 -= s.x; y4 -= s.y; z4 -= s.z;
                        *p = src[(int64_t)y4*s.sx*s.sz + (int64_t)z4*s.sx + x4];
                    }
                    else
                    {
                        *p = getNetherBiome(nn, x4, y4, z4, NULL);
                    }
                    p++;
                }
            }
        }
        return 0;
    }
    else
    {
        return mapNether3D(nn, out, r, 1.0);
    }
}


void setEndSeed(EndNoise *en, int mc, uint64_t seed)
{
    uint64_t s;
    setSeed(&s, seed);
    skipNextN(&s, 17292);
    perlinInit(&en->perlin, &s);
    en->mc = mc;
}

static int getEndBiome(int hx, int hz, const uint16_t *hmap, int hw)
{
    int i, j;
    const uint16_t ds[26] = { // (25-2*i)*(25-2*i)
        //  0    1    2    3    4    5    6    7    8    9   10   11   12
          625, 529, 441, 361, 289, 225, 169, 121,  81,  49,  25,   9,   1,
        // 13   14   15   16   17   18   19   20   21   22   23   24,  25
            1,   9,  25,  49,  81, 121, 169, 225, 289, 361, 441, 529, 625,
    };

    const uint16_t *p_dsi = ds + (hx < 0);
    const uint16_t *p_dsj = ds + (hz < 0);
    const uint16_t *p_elev = hmap;
    uint32_t h;

    if (abs(hx) <= 15 && abs(hz) <= 15)
        h = 64 * (hx*hx + hz*hz);
    else
        h = 14401;

    for (j = 0; j < 25; j++)
    {
        uint16_t dsj = p_dsj[j];
        uint16_t e;
        uint32_t u;

        // force unroll for(i=0;i<25;i++) in a cross compatible way
        #define x5(i,x)    { x; i++; x; i++; x; i++; x; i++; x; i++; }
        #define for25(i,x) { i = 0; x5(i,x) x5(i,x) x5(i,x) x5(i,x) x5(i,x) }
        for25(i,
            if unlikely(e = p_elev[i])
            {
                if ((u = (p_dsi[i] + (uint32_t)dsj) * e) < h)
                    h = u;
            }
        );
        #undef for25
        #undef x5
        p_elev += hw;
    }

    if (h < 3600)
        return end_highlands;
    else if (h <= 10000)
        return end_midlands;
    else if (h <= 14400)
        return end_barrens;

    return small_end_islands;
}

int mapEndBiome(const EndNoise *en, int *out, int x, int z, int w, int h)
{
    int64_t i, j;
    int64_t hw = w + 26;
    int64_t hh = h + 26;
    uint16_t *hmap = (uint16_t*) malloc(sizeof(*hmap) * hw * hh);

    for (j = 0; j < hh; j++)
    {
        for (i = 0; i < hw; i++)
        {
            int64_t rx = x + i - 12;
            int64_t rz = z + j - 12;
            uint64_t rsq = rx * rx + rz * rz;
            uint16_t v = 0;
            if (rsq > 4096 && sampleSimplex2D(&en->perlin, rx, rz) < -0.9f)
            {
                //v = (llabs(rx) * 3439 + llabs(rz) * 147) % 13 + 9;
                v = (unsigned int)(
                        fabsf((float)rx) * 3439.0f + fabsf((float)rz) * 147.0f
                    ) % 13 + 9;
                v *= v;
            }
            hmap[(int64_t)j*hw+i] = v;
        }
    }

    for (j = 0; j < h; j++)
    {
        for (i = 0; i < w; i++)
        {
            int64_t hx = (i+x);
            int64_t hz = (j+z);
            uint64_t rsq = hx * hx + hz * hz;

            if (rsq <= 4096L)
                out[j*w+i] = the_end;
            else
            {
                hx = 2*hx + 1;
                hz = 2*hz + 1;
                if (en->mc > MC_1_13)
                {   // add outer end rings
                    rsq = hx * hx + hz * hz;
                    if ((int)rsq < 0)
                    {
                        out[j*w+i] = end_barrens;
                        continue;
                    }
                }
                uint16_t *p_elev = &hmap[(hz/2-z)*hw + (hx/2-x)];
                out[j*w+i] = getEndBiome(hx, hz, p_elev, hw);
            }
        }
    }

    free(hmap);
    return 0;
}

int mapEnd(const EndNoise *en, int *out, int x, int z, int w, int h)
{
    int cx = x >> 2;
    int cz = z >> 2;
    int64_t cw = ((x+w) >> 2) + 1 - cx;
    int64_t ch = ((z+h) >> 2) + 1 - cz;

    int *buf = (int*) malloc(sizeof(int) * cw * ch);
    mapEndBiome(en, buf, cx, cz, cw, ch);

    int i, j;

    for (j = 0; j < h; j++)
    {
        int cj = ((z+j) >> 2) - cz;
        for (i = 0; i < w; i++)
        {
            int ci = ((x+i) >> 2) - cx;
            int v = buf[cj*cw+ci];
            out[j*w+i] = v;
        }
    }

    free(buf);
    return 0;
}

/* Samples the End height. The coordinates used here represent eight blocks per
 * cell. By default a range of 12 cells is sampled, which can be overriden for
 * optimization purposes.
 */
float getEndHeightNoise(const EndNoise *en, int x, int z, int range)
{
    int hx = x / 2;
    int hz = z / 2;
    int oddx = x % 2;
    int oddz = z % 2;
    int i, j;

    int64_t h = 64 * (x*(int64_t)x + z*(int64_t)z);
    if (range == 0)
        range = 12;

    for (j = -range; j <= range; j++)
    {
        for (i = -range; i <= range; i++)
        {
            int64_t rx = hx + i;
            int64_t rz = hz + j;
            uint64_t rsq = rx*rx + rz*rz;
            uint16_t v = 0;
            if (rsq > 4096 && sampleSimplex2D(&en->perlin, rx, rz) < -0.9f)
            {
                //v = (llabs(rx) * 3439 + llabs(rz) * 147) % 13 + 9;
                v = (unsigned int)(
                        fabsf((float)rx) * 3439.0f + fabsf((float)rz) * 147.0f
                    ) % 13 + 9;
                rx = (oddx - i * 2);
                rz = (oddz - j * 2);
                rsq = rx*rx + rz*rz;
                int64_t noise = rsq * v*v;
                if (noise < h)
                    h = noise;
            }
        }
    }

    float ret = 100 - sqrtf((float) h);
    if (ret < -100) ret = -100;
    if (ret > 80) ret = 80;
    return ret;
}

void sampleNoiseColumnEnd(double column[],
    const SurfaceNoise *sn, const EndNoise *en, int x, int z,
    int colymin, int colymax)
{
    // clamped (32 + 46 - y) / 64.0
    static const double upper_drop[] = {
           1.0,    1.0,    1.0,    1.0,    1.0,    1.0,    1.0,    1.0, // 0-7
           1.0,    1.0,    1.0,    1.0,    1.0,    1.0,    1.0, 63./64, // 8-15
        62./64, 61./64, 60./64, 59./64, 58./64, 57./64, 56./64, 55./64, // 16-23
        54./64, 53./64, 52./64, 51./64, 50./64, 49./64, 48./64, 47./64, // 24-31
        46./64 // 32
    };
    // clamped (y - 1) / 7.0
    static const double lower_drop[] = {
          0.0,  0.0, 1./7, 2./7, 3./7, 4./7, 5./7, 6./7, // 0-7
          1.0,  1.0,  1.0,  1.0,  1.0,  1.0,  1.0,  1.0, // 8-15
          1.0,  1.0,  1.0,  1.0,  1.0,  1.0,  1.0,  1.0, // 16-23
          1.0,  1.0,  1.0,  1.0,  1.0,  1.0,  1.0,  1.0, // 24-31
          1.0, // 32
    };

    int y;
    if (en->mc > MC_1_13)
    {   // add outer end rings
        uint64_t rsq = (uint64_t) x * x + (uint64_t) z * z;
        if ((int)rsq < 0)
        {
            for (y = colymin; y <= colymax; y++)
                column[y - colymin] = nan("");
            return;
        }
    }

    // depth is between [-108, +72]
    // noise is between [-128, +128]
    // for a sold block we need the upper drop as:
    //  (72 + 128) * u - 3000 * (1-u) > 0 => upper_drop = u < 15/16
    // which occurs at y = 18 for the highest relevant noise cell
    // for the lower drop we need:
    //  (72 + 128) * l - 30 * (1-l) > 0 => lower_drop = l > 3/23
    // which occurs at y = 3 for the lowest relevant noise cell

    double depth = getEndHeightNoise(en, x, z, 0) - 8.0f;
    for (y = colymin; y <= colymax; y++)
    {
        if (lower_drop[y] == 0.0) {
            column[y - colymin] = -30;
            continue;
        }
        double noise = sampleSurfaceNoiseBetween(sn, x, y, z, -128, +128);
        double clamped = noise + depth;
        clamped = lerp(upper_drop[y], -3000, clamped);
        clamped = lerp(lower_drop[y], -30, clamped);
        column[y - colymin] = clamped;
    }
}

/* Given bordering noise columns and a fractional position between those,
 * determine the surface block height (i.e. where the interpolated noise > 0).
 * Note that the noise columns should be of size: ncolxz[ colymax-colymin+1 ]
 */
int getSurfaceHeight(
        const double ncol00[], const double ncol01[],
        const double ncol10[], const double ncol11[],
        int colymin, int colymax, int blockspercell, double dx, double dz)
{
    int y, celly;
    for (celly = colymax-1; celly >= colymin; celly--)
    {
        int idx = celly - colymin;
        double v000 = ncol00[idx];
        double v001 = ncol01[idx];
        double v100 = ncol10[idx];
        double v101 = ncol11[idx];
        double v010 = ncol00[idx+1];
        double v011 = ncol01[idx+1];
        double v110 = ncol10[idx+1];
        double v111 = ncol11[idx+1];

        for (y = blockspercell - 1; y >= 0; y--)
        {
            double dy = y / (double) blockspercell;
            double noise = lerp3(dy, dx, dz, // Note: not x, y, z
                v000, v010, v100, v110,
                v001, v011, v101, v111);
            if (noise > 0)
                return celly * blockspercell + y;
        }
    }
    return 0;
}

int getEndSurfaceHeight(int mc, uint64_t seed, int x, int z)
{
    EndNoise en;
    setEndSeed(&en, mc, seed);

    SurfaceNoise sn;
    initSurfaceNoise(&sn, DIM_END, seed);

    // end noise columns vary on a grid of cell size = eight
    int cellx = (x >> 3);
    int cellz = (z >> 3);
    double dx = (x & 7) / 8.0;
    double dz = (z & 7) / 8.0;

    // abusing enum for local compile time constants rather than enumeration
    enum { y0 = 0, y1 = 32, yn = y1-y0+1 };
    double ncol00[yn];
    double ncol01[yn];
    double ncol10[yn];
    double ncol11[yn];
    sampleNoiseColumnEnd(ncol00, &sn, &en, cellx, cellz, y0, y1);
    sampleNoiseColumnEnd(ncol01, &sn, &en, cellx, cellz+1, y0, y1);
    sampleNoiseColumnEnd(ncol10, &sn, &en, cellx+1, cellz, y0, y1);
    sampleNoiseColumnEnd(ncol11, &sn, &en, cellx+1, cellz+1, y0, y1);

    return getSurfaceHeight(ncol00, ncol01, ncol10, ncol11, y0, y1, 4, dx, dz);
}

int mapEndSurfaceHeight(float *y, const EndNoise *en, const SurfaceNoise *sn,
    int x, int z, int w, int h, int scale, int ymin)
{
    if (scale != 1 && scale != 2 && scale != 4 && scale != 8)
        return 1;

    int y0 = ymin >> 2;
    if (y0 <  2) y0 =  2;
    if (y0 > 17) y0 = 17;
    int y1 = 18;
    int yn = y1 - y0 + 1;
    double cellmid = scale > 1 ? scale / 16.0 : 0;
    int cellsiz = 8 / scale;
    int cx = floordiv(x, cellsiz);
    int cz = floordiv(z, cellsiz);
    int cw = floordiv(x + w - 1, cellsiz) - cx + 2;
    int i, j;

    double *buf = malloc(sizeof(double) * yn * cw * 2);
    double *ncol[2];
    ncol[0] = buf;
    ncol[1] = buf + yn * cw;

    for (i = 0; i < cw; i++)
        sampleNoiseColumnEnd(ncol[1]+i*yn, sn, en, cx+i, cz+0, y0, y1);

    for (j = 0; j < h; j++)
    {
        int cj = floordiv(z + j, cellsiz);
        int dj = z + j - cj * cellsiz;
        if (j == 0 || dj == 0)
        {
            double *tmp = ncol[0];
            ncol[0] = ncol[1];
            ncol[1] = tmp;
            for (i = 0; i < cw; i++)
                sampleNoiseColumnEnd(ncol[1]+i*yn, sn, en, cx+i, cj+1, y0, y1);
        }

        for (i = 0; i < w; i++)
        {
            int ci = floordiv(x + i, cellsiz);
            int di = x + i - ci * cellsiz;
            double dx = di / (double) cellsiz + cellmid;
            double dz = dj / (double) cellsiz + cellmid;
            double *ncol0 = ncol[0] + (ci - cx) * yn;
            double *ncol1 = ncol[1] + (ci - cx) * yn;
            y[j*w+i] = getSurfaceHeight(ncol0, ncol1, ncol0+yn, ncol1+yn,
                y0, y1, 4, dx, dz);
        }
    }

    free(buf);
    return 0;
}

int genEndScaled(const EndNoise *en, int *out, Range r, int mc, uint64_t sha)
{
    if (mc < MC_1_0)
        return 1;
    if (r.sy == 0)
        r.sy = 1;

    if (mc <= MC_1_8)
    {
        uint64_t i, siz = (uint64_t)r.sx*r.sy*r.sz;
        for (i = 0; i < siz; i++)
            out[i] = the_end;
        return 0;
    }

    int err, iy;

    if (r.scale == 1)
    {
        Range s = getVoronoiSrcRange(r);
        err = mapEnd(en, out, s.x, s.z, s.sx, s.sz);
        if (err) return err;

        if (mc <= MC_1_14)
        {   // up to 1.14 voronoi noise is planar
            Layer lvoronoi;
            memset(&lvoronoi, 0, sizeof(Layer));
            lvoronoi.startSalt = getLayerSalt(10);
            err = mapVoronoi114(&lvoronoi, out, r.x, r.z, r.sx, r.sz);
            if (err) return err;
        }
        else
        {   // in 1.15 voronoi noise varies vertically in the End
            int *src = out + (int64_t)r.sx*r.sy*r.sz;
            memmove(src, out, sizeof(int)*s.sx*s.sz);
            for (iy = 0; iy < r.sy; iy++)
            {
                mapVoronoiPlane(
                    sha, out+r.sx*r.sz*iy, src,
                    r.x,r.z,r.sx,r.sz, r.y+iy,
                    s.x,s.z,s.sx,s.sz);
            }
            return 0; // 3D expansion is done => return
        }
    }
    else if (r.scale == 4)
    {
        err = mapEnd(en, out, r.x, r.z, r.sx, r.sz);
        if (err) return err;
    }
    else if (r.scale == 16)
    {
        err = mapEndBiome(en, out, r.x, r.z, r.sx, r.sz);
        if (err) return err;
    }
    else
    {
        float d = r.scale / 8.0;
        int i, j;
        for (j = 0; j < r.sz; j++)
        {
            for (i = 0; i < r.sx; i++)
            {
                int64_t hx = (int64_t)((i+r.x) * d);
                int64_t hz = (int64_t)((j+r.z) * d);
                uint64_t rsq = hx*hx + hz*hz;
                if (rsq <= 16384L)
                {
                    out[j*r.sx+i] = the_end;
                    continue;
                }
                else if (mc > MC_1_13 && (int)(rsq) < 0)
                {
                    out[j*r.sx+i] = end_barrens;
                    continue;
                }
                float h = getEndHeightNoise(en, hx, hz, 4);
                if (h > 40)
                    out[j*r.sx+i] = end_highlands;
                else if (h >= 0)
                    out[j*r.sx+i] = end_midlands;
                else if (h >= -20)
                    out[j*r.sx+i] = end_barrens;
                else
                    out[j*r.sx+i] = small_end_islands;
            }
        }
    }

    // expanding 2D into 3D
    for (iy = 1; iy < r.sy; iy++)
    {
        int64_t i, siz = (int64_t)r.sx*r.sz;
        for (i = 0; i < siz; i++)
            out[iy*siz + i] = out[i];
    }

    return 0;
}


//==============================================================================
// Overworld and Nether Biome Generation 1.18
//==============================================================================

// The climate noises of 1.18+: md5 salts are those of "minecraft:temperature",
// "minecraft:vegetation", "minecraft:continentalness", "minecraft:erosion",
// "minecraft:offset" and "minecraft:ridge" (or their "_large" variants).
static const ClimateNoiseSpec g_climate_specs[NP_MAX] = {
    [NP_TEMPERATURE] = { {1.5, 0, 1, 0, 0, 0, 0, 0, 0}, 6, {-10, -12}, {{0x5c7e6b29735f0d7f, 0xf7d86f1bbc734988}, {0x944b0073edf549db, 0x4ff44347e9d22b96}} },
    [NP_HUMIDITY] = { {1, 1, 0, 0, 0, 0, 0, 0, 0}, 6, {-8, -10}, {{0x81bb4d22e8dc168e, 0xf1c8b4bea16303cd}, {0x71b8ab943dbd5301, 0xbb63ddcf39ff7a2b}} },
    [NP_CONTINENTALNESS] = { {1, 1, 2, 2, 2, 1, 1, 1, 1}, 9, {-9, -11}, {{0x83886c9d0ae3a662, 0xafa638a61b42e8ad}, {0x9a3f51a113fce8dc, 0xee2dbd157e5dcdad}} },
    [NP_EROSION] = { {1, 1, 0, 1, 1, 0, 0, 0, 0}, 5, {-9, -11}, {{0xd02491e6058f6fd8, 0x4792512c94c17a80}, {0x8c984b1f8702a951, 0xead7b1f92bae535f}} },
    [NP_SHIFT] = { {1, 1, 1, 0, 0, 0, 0, 0, 0}, 4, {-3, -3}, {{0x080518cf6af25384, 0x3f3dfb40a54febd5}, {0x080518cf6af25384, 0x3f3dfb40a54febd5}} },
    [NP_WEIRDNESS] = { {1, 2, 1, 0, 0, 0, 0, 0, 0}, 6, {-7, -7}, {{0xefc8ef4d36102b34, 0x1beeeb324a0f24ea}, {0xefc8ef4d36102b34, 0x1beeeb324a0f24ea}} },
};

const ClimateNoiseSpec *getClimateNoiseSpec(int nptype)
{
    if (nptype < 0 || nptype >= NP_MAX)
        return NULL;
    return &g_climate_specs[nptype];
}

static int init_climate_seed(
    DoublePerlinNoise *dpn, PerlinNoise *oct,
    uint64_t xlo, uint64_t xhi, int large, int nptype, int nmax,
    PerlinJob *jobs, int *njobs
    )
{
    const ClimateNoiseSpec *spec = getClimateNoiseSpec(nptype);
    if (!spec)
    {
        printf("unsupported climate parameter %d\n", nptype);
        exit(1);
    }
    large = large ? 1 : 0;
    Xoroshiro pxr;
    pxr.lo = xlo ^ spec->md5[large][0];
    pxr.hi = xhi ^ spec->md5[large][1];
    return xDoublePerlinInitDeferred(dpn, &pxr, oct, spec->amp, spec->omin[large],
        spec->len, nmax, jobs, njobs);
}

int setBiomeSeedJobs(BiomeNoise *bn, uint64_t seed, int large, uint32_t mask,
    PerlinJob *jobs)
{
    Xoroshiro pxr;
    xSetSeed(&pxr, seed);
    uint64_t xlo = xNextLong(&pxr);
    uint64_t xhi = xNextLong(&pxr);

    int njobs = 0, nrun = 0;
    int n = 0, i = 0;
    for (; i < NP_MAX; i++)
    {
        int j0 = njobs;
        n += init_climate_seed(&bn->climate[i], bn->oct+n, xlo, xhi, large, i, -1,
            jobs, &njobs);
        if (mask & (1U << i))
        {   // keep the jobs of the requested parameters
            memmove(jobs + nrun, jobs + j0, (njobs - j0) * sizeof(*jobs));
            nrun += njobs - j0;
        }
        njobs = nrun;
    }

    if ((size_t)n > sizeof(bn->oct) / sizeof(*bn->oct))
    {
        printf("setBiomeSeed(): BiomeNoise is malformed, buffer too small\n");
        exit(1);
    }
    bn->nptype = -1;
    return nrun;
}

void setBiomeSeedParts(BiomeNoise *bn, uint64_t seed, int large, uint32_t mask)
{
    // all octaves are collected first, so their initializations can interleave
    PerlinJob jobs[sizeof(bn->oct) / sizeof(*bn->oct)];
    int njobs = setBiomeSeedJobs(bn, seed, large, mask, jobs);
    xPerlinInitJobs(jobs, njobs);
}

void setBiomeSeed(BiomeNoise *bn, uint64_t seed, int large)
{
    setBiomeSeedParts(bn, seed, large, (1U << NP_MAX) - 1);
}

void setBetaBiomeSeed(BiomeNoiseBeta *bnb, uint64_t seed)
{
    uint64_t seedScratch;
    setSeed(&seedScratch, seed*9871);
    octaveInitBeta(bnb->climate, &seedScratch, bnb->oct,
        4, 0.025/1.5, 0.25, 0.55, 2.0);
    setSeed(&seedScratch, seed*39811);
    octaveInitBeta(bnb->climate+1, &seedScratch, bnb->oct+4,
        4, 0.05/1.5, 1./3, 0.55, 2.0);
    setSeed(&seedScratch, seed*0x84a59L);
    octaveInitBeta(bnb->climate+2, &seedScratch, bnb->oct+8,
        2, 0.25/1.5, 10./17, 0.55, 2.0);
    bnb->nptype = -1;
}


enum { SP_CONTINENTALNESS, SP_EROSION, SP_RIDGES, SP_WEIRDNESS };

static void addSplineVal(Spline *rsp, float loc, Spline *val, float der)
{
    rsp->loc[rsp->len] = loc;
    rsp->val[rsp->len] = val;
    rsp->der[rsp->len] = der;
    rsp->len++;
    //if (rsp->len > 12) {
    //    printf("addSplineVal(): too many spline points\n");
    //    exit(1);
    //}
}

static Spline *createFixSpline(SplineStack *ss, float val)
{
    FixSpline *sp = &ss->fstack[ss->flen++];
    sp->len = 1;
    // TerrainProvider.AMPLIFIED_OFFSET: only the values are transformed, the
    // derivatives of the spline points are those of the default world
    if (ss->amplified && val > 0)
        val *= 2.0F;
    sp->val = val;
    return (Spline*)sp;
}

static float getOffsetValue(float weirdness, float continentalness)
{
    float f0 = 1.0F - (1.0F - continentalness) * 0.5F;
    float f1 = 0.5F * (1.0F - continentalness);
    float f2 = (weirdness + 1.17F) * 0.46082947F;
    float off = f2 * f0 - f1;
    if (weirdness < -0.7F)
        return off > -0.2222F ? off : -0.2222F;
    else
        return off > 0 ? off : 0;
}

static Spline *createSpline_38219(SplineStack *ss, float f, int bl)
{
    Spline *sp = &ss->stack[ss->len++];
    sp->typ = SP_RIDGES;

    float i = getOffsetValue(-1.0F, f);
    float k = getOffsetValue( 1.0F, f);
    float l = 1.0F - (1.0F - f) * 0.5F;
    float u = 0.5F * (1.0F - f);
    l = u / (0.46082947F * l) - 1.17F;

    if (-0.65F < l && l < 1.0F)
    {
        float p, q, r, s;
        u = getOffsetValue(-0.65F, f);
        p = getOffsetValue(-0.75F, f);
        q = (p - i) * 4.0F;
        r = getOffsetValue(l, f);
        s = (k - r) / (1.0F - l);

        addSplineVal(sp, -1.0F,     createFixSpline(ss, i), q);
        addSplineVal(sp, -0.75F,    createFixSpline(ss, p), 0);
        addSplineVal(sp, -0.65F,    createFixSpline(ss, u), 0);
        addSplineVal(sp, l-0.01F,   createFixSpline(ss, r), 0);
        addSplineVal(sp, l,         createFixSpline(ss, r), s);
        addSplineVal(sp, 1.0F,      createFixSpline(ss, k), s);
    }
    else
    {
        u = (k - i) * 0.5F;
        if (bl) {
            addSplineVal(sp, -1.0F, createFixSpline(ss, i > 0.2 ? i : 0.2), 0);
            addSplineVal(sp,  0.0F, createFixSpline(ss, lerp(0.5F, i, k)), u);
        } else {
            addSplineVal(sp, -1.0F, createFixSpline(ss, i), u);
        }
        addSplineVal(sp, 1.0F,      createFixSpline(ss, k), u);
    }
    return sp;
}

static Spline *createFlatOffsetSpline(
    SplineStack *ss, float f, float g, float h, float i, float j, float k)
{
    Spline *sp = &ss->stack[ss->len++];
    sp->typ = SP_RIDGES;

    float l = 0.5F * (g - f); if (l < k) l = k;
    float m = 5.0F * (h - g);

    addSplineVal(sp, -1.0F, createFixSpline(ss, f), l);
    addSplineVal(sp, -0.4F, createFixSpline(ss, g), l < m ? l : m);
    addSplineVal(sp,  0.0F, createFixSpline(ss, h), m);
    addSplineVal(sp,  0.4F, createFixSpline(ss, i), 2.0F*(i-h));
    addSplineVal(sp,  1.0F, createFixSpline(ss, j), 0.7F*(j-i));

    return sp;
}

static Spline *createLandSpline(
    SplineStack *ss, float f, float g, float h, float i, float j, float k, int bl)
{
    Spline *sp1 = createSpline_38219(ss, lerp(i, 0.6F, 1.5F), bl);
    Spline *sp2 = createSpline_38219(ss, lerp(i, 0.6F, 1.0F), bl);
    Spline *sp3 = createSpline_38219(ss, i, bl);
    const float ih = 0.5F * i;
    Spline *sp4 = createFlatOffsetSpline(ss, f-0.15F, ih, ih, ih, i*0.6F, 0.5F);
    Spline *sp5 = createFlatOffsetSpline(ss, f, j*i, g*i, ih, i*0.6F, 0.5F);
    Spline *sp6 = createFlatOffsetSpline(ss, f, j, j, g, h, 0.5F);
    Spline *sp7 = createFlatOffsetSpline(ss, f, j, j, g, h, 0.5F);

    Spline *sp8 = &ss->stack[ss->len++];
    sp8->typ = SP_RIDGES;
    addSplineVal(sp8, -1.0F, createFixSpline(ss, f), 0.0F);
    addSplineVal(sp8, -0.4F, sp6, 0.0F);
    addSplineVal(sp8,  0.0F, createFixSpline(ss, h + 0.07F), 0.0F);

    Spline *sp9 = createFlatOffsetSpline(ss, -0.02F, k, k, g, h, 0.0F);
    Spline *sp = &ss->stack[ss->len++];
    sp->typ = SP_EROSION;
    addSplineVal(sp, -0.85F, sp1, 0.0F);
    addSplineVal(sp, -0.7F,  sp2, 0.0F);
    addSplineVal(sp, -0.4F,  sp3, 0.0F);
    addSplineVal(sp, -0.35F, sp4, 0.0F);
    addSplineVal(sp, -0.1F,  sp5, 0.0F);
    addSplineVal(sp,  0.2F,  sp6, 0.0F);
    if (bl) {
        addSplineVal(sp, 0.4F,  sp7, 0.0F);
        addSplineVal(sp, 0.45F, sp8, 0.0F);
        addSplineVal(sp, 0.55F, sp8, 0.0F);
        addSplineVal(sp, 0.58F, sp7, 0.0F);
    }
    addSplineVal(sp, 0.7F, sp9, 0.0F);
    return sp;
}

float getSpline(const Spline *sp, const float *vals)
{
    if (!sp || sp->len <= 0 || sp->len >= 12)
    {
        printf("getSpline(): bad parameters\n");
        exit(1);
    }

    if (sp->len == 1)
        return ((FixSpline*)sp)->val;

    float f = vals[sp->typ];
    int i;

    for (i = 0; i < sp->len; i++)
        if (sp->loc[i] >= f)
            break;
    if (i == 0 || i == sp->len)
    {
        if (i) i--;
        float v = getSpline(sp->val[i], vals);
        return v + sp->der[i] * (f - sp->loc[i]);
    }
    const Spline *sp1 = sp->val[i-1];
    const Spline *sp2 = sp->val[i];
    float g = sp->loc[i-1];
    float h = sp->loc[i];
    float k = (f - g) / (h - g);
    float l = sp->der[i-1];
    float m = sp->der[i];
    float n = getSpline(sp1, vals);
    float o = getSpline(sp2, vals);
    float p = l * (h - g) - (o - n);
    float q = -m * (h - g) + (o - n);
    float r = lerp(k, n, o) + k * (1.0F - k) * lerp(k, p, q);
    return r;
}

void initBiomeNoise(BiomeNoise *bn, int mc)
{
    initBiomeNoiseEx(bn, mc, 0);
}

void initBiomeNoiseEx(BiomeNoise *bn, int mc, int amplified)
{
    SplineStack *ss = &bn->ss;
    memset(ss, 0, sizeof(*ss));
    ss->amplified = amplified != 0;
    bn->amplified = amplified != 0;
    Spline *sp = &ss->stack[ss->len++];
    sp->typ = SP_CONTINENTALNESS;

    Spline *sp1 = createLandSpline(ss, -0.15F, 0.00F, 0.0F, 0.1F, 0.00F, -0.03F, 0);
    Spline *sp2 = createLandSpline(ss, -0.10F, 0.03F, 0.1F, 0.1F, 0.01F, -0.03F, 0);
    Spline *sp3 = createLandSpline(ss, -0.10F, 0.03F, 0.1F, 0.7F, 0.01F, -0.03F, 1);
    Spline *sp4 = createLandSpline(ss, -0.05F, 0.03F, 0.1F, 1.0F, 0.01F,  0.01F, 1);

    addSplineVal(sp, -1.10F, createFixSpline(ss,  0.044F), 0.0F);
    addSplineVal(sp, -1.02F, createFixSpline(ss, -0.2222F), 0.0F);
    addSplineVal(sp, -0.51F, createFixSpline(ss, -0.2222F), 0.0F);
    addSplineVal(sp, -0.44F, createFixSpline(ss, -0.12F), 0.0F);
    addSplineVal(sp, -0.18F, createFixSpline(ss, -0.12F), 0.0F);
    addSplineVal(sp, -0.16F, sp1, 0.0F);
    addSplineVal(sp, -0.15F, sp1, 0.0F);
    addSplineVal(sp, -0.10F, sp2, 0.0F);
    addSplineVal(sp,  0.25F, sp3, 0.0F);
    addSplineVal(sp,  1.00F, sp4, 0.0F);

    bn->sp = sp;
    bn->mc = mc;
}


void getBiomeNoisePos(const BiomeNoise *bn, int x, int z, uint32_t sample_flags,
    double *px, double *pz)
{
    *px = x;
    *pz = z;
    if (!(sample_flags & SAMPLE_NO_SHIFT))
    {
        *px += sampleDoublePerlin(&bn->climate[NP_SHIFT], x, 0, z) * 4.0;
        *pz += sampleDoublePerlin(&bn->climate[NP_SHIFT], z, x, 0) * 4.0;
    }
}

int64_t sampleBiomeNoisePara(const BiomeNoise *bn, int nptype, double px, double pz)
{
    float v = sampleDoublePerlin(&bn->climate[nptype], px, 0, pz);
    return (int64_t)(10000.0F*v);
}

// The climate of a 1.18+ biome sample apart from the depth: all of it is
// sampled at y = 0, so it is the same for every y of a column.
typedef struct
{
    float t, h, c, e, w;
    float off; // offset spline + 0.015 (unset with SAMPLE_NO_DEPTH)
} ColumnClimate;

enum { COLUMN_NO_TEMP_HUMID = 0x100 };

static void sampleColumnClimate(const BiomeNoise *bn, ColumnClimate *cc,
    int x, int z, uint32_t sample_flags)
{
    double px, pz;
    getBiomeNoisePos(bn, x, z, sample_flags, &px, &pz);

    cc->c = sampleDoublePerlin(&bn->climate[NP_CONTINENTALNESS], px, 0, pz);
    cc->e = sampleDoublePerlin(&bn->climate[NP_EROSION], px, 0, pz);
    cc->w = sampleDoublePerlin(&bn->climate[NP_WEIRDNESS], px, 0, pz);
    cc->off = 0;

    if (!(sample_flags & SAMPLE_NO_DEPTH))
    {
        float np_param[] = {
            cc->c, cc->e,
            -3.0F * ( fabsf( fabsf(cc->w) - 0.6666667F ) - 0.33333334F ), cc->w,
        };
        cc->off = getSpline(bn->sp, np_param) + 0.015F;
    }

    cc->t = cc->h = 0;
    if (!(sample_flags & COLUMN_NO_TEMP_HUMID))
    {
        cc->t = sampleDoublePerlin(&bn->climate[NP_TEMPERATURE], px, 0, pz);
        cc->h = sampleDoublePerlin(&bn->climate[NP_HUMIDITY], px, 0, pz);
    }
}

static inline float columnDepth(const ColumnClimate *cc, int y)
{
    double off = cc->off;
    //double py = y + sampleDoublePerlin(&bn->shift, y, z, x) * 4.0;
    float d = 1.0 - (y * 4) / 128.0 - 83.0/160.0 + off;
    return d;
}

static int columnBiome(const BiomeNoise *bn, const ColumnClimate *cc, int y,
    int64_t *np, uint64_t *dat, uint32_t sample_flags)
{
    float d = 0;
    if (!(sample_flags & SAMPLE_NO_DEPTH))
        d = columnDepth(cc, y);

    int64_t l_np[6];
    int64_t *p_np = np ? np : l_np;
    p_np[0] = (int64_t)(10000.0F*cc->t);
    p_np[1] = (int64_t)(10000.0F*cc->h);
    p_np[2] = (int64_t)(10000.0F*cc->c);
    p_np[3] = (int64_t)(10000.0F*cc->e);
    p_np[4] = (int64_t)(10000.0F*d);
    p_np[5] = (int64_t)(10000.0F*cc->w);

    int id = none;
    if (!(sample_flags & SAMPLE_NO_BIOME))
        id = climateToBiome(bn->mc, (const uint64_t*)p_np, dat);
    return id;
}

/// Biome sampler for MC 1.18
int sampleBiomeNoise(const BiomeNoise *bn, int64_t *np, int x, int y, int z,
    uint64_t *dat, uint32_t sample_flags)
{
    if (bn->nptype >= 0)
    {   // initialized for a specific climate parameter
        if (np)
            memset(np, 0, NP_MAX*sizeof(*np));
        int64_t id = (int64_t) (10000.0 * sampleClimatePara(bn, np, x, z));
        return (int) id;
    }

    ColumnClimate cc;
    sampleColumnClimate(bn, &cc, x, z, sample_flags & ~COLUMN_NO_TEMP_HUMID);
    return columnBiome(bn, &cc, y, np, dat, sample_flags);
}

int64_t sampleBiomeNoiseDepth(const BiomeNoise *bn, int x, int y, int z,
    uint32_t sample_flags)
{
    ColumnClimate cc;
    sampleColumnClimate(bn, &cc, x, z,
        (sample_flags & ~SAMPLE_NO_DEPTH) | COLUMN_NO_TEMP_HUMID);
    float d = columnDepth(&cc, y);
    return (int64_t)(10000.0F*d);
}

void reliefNoiseInit(ReliefNoise *rn)
{
    rn->sn = NULL;
    rn->tn = NULL;
}

void reliefNoiseFree(ReliefNoise *rn)
{
    free(rn->sn);
    free(rn->tn);
    rn->sn = NULL;
    rn->tn = NULL;
}

// Value of the density "overworld/sloped_cheese" at the corner of a noise cell
// (4 by 8 by 4 blocks; x and z in biome coordinates, k = y / 8) where the
// continentalness is so low that "factor" is the constant 3.95 and
// "jaggedness" is zero. @base is the depth at y = 0 (the offset included).
// quarter_negative(v) = v < 0 ? v / 4 : v, and the surface is where the sum
// with the 3D noise crosses zero. The vanilla final density interpolates this
// linearly between the corners (and is solid where it is positive).
static double reliefDensity(const SurfaceNoise *sn, double base, int x, int k, int z)
{
    double v = (base - k * 8 / 128.0) * 3.95;
    if (v < 0)
        v *= 0.25;
    return 4.0 * v + sampleSurfaceNoise(sn, x, k, z) / 128.0;
}

double sampleBiomeNoiseRelief(const BiomeNoise *bn, ReliefNoise *rn,
    uint64_t seed, int x, int z)
{
    if (bn->amplified)
    {   // the depth height means nothing here: the real surface everywhere
        const TerrainNoise *tn = rn->tn;
        if (!tn)
        {
            rn->tn = (TerrainNoise*) malloc(sizeof(*rn->tn));
            if (rn->tn)
                initTerrainNoise(rn->tn, seed);
            tn = rn->tn ? rn->tn : getThreadTerrainNoise(seed);
        }
        return sampleTerrainSurface(bn, tn, x, z, 0) + 0.5;
    }

    // fully relief up to this continentalness, then blended out to the depth
    // height at the second one; below -0.19 factor and jaggedness are
    // constant, so the density formula holds throughout
    const double c_full = -1.0, c_none = -0.9;

    ColumnClimate cc;
    sampleColumnClimate(bn, &cc, x, z, COLUMN_NO_TEMP_HUMID);
    double flat = (int64_t)(10000.0F * columnDepth(&cc, 0)) / 76.0;
    if (!(cc.c < c_none))
        return flat;

    double t = (cc.c - c_full) / (c_none - c_full);
    t = t < 0 ? 0 : t;
    double wgt = 1.0 - t * t * (3.0 - 2.0 * t);

    if (!rn->sn)
    {
        rn->sn = (SurfaceNoise*) malloc(sizeof(*rn->sn));
        if (!rn->sn)
            return flat;
        initSurfaceNoise118(rn->sn, seed);
    }
    const SurfaceNoise *sn = rn->sn;

    // the depth is base - y / 128; the noise is below about 0.45 in absolute
    // value, which moves the surface up by 3.95 * 0.45 * 128 / 4 < 20 blocks
    double base = 1.0 - 83.0 / 160.0 + cc.off;
    double y0 = base * 128.0;
    int k = (int) ceil((y0 + 20.0) / 8.0);
    double f = reliefDensity(sn, base, x, k, z);
    int n;
    for (n = 0; f > 0 && n < 16; n++)
        f = reliefDensity(sn, base, x, ++k, z);
    double root = flat;
    for (n = 0; n < 40; n++)
    {   // the topmost sign change: empty at k + 1, solid at k
        double d = reliefDensity(sn, base, x, --k, z);
        if (d > 0)
        {
            root = 8.0 * k + 8.0 * d / (d - f) + 0.5;
            break;
        }
        f = d;
    }
    return flat + wgt * (root - flat);
}


//==============================================================================
// Overworld (1.18+) Terrain
//==============================================================================

// CubicSpline.Multipoint.apply() on a spline table (tables/terrain_splines.h),
// in float arithmetic like the game.
static float getTerrainSpline(const TerrainSplineNode *nodes,
    const TerrainSplinePoint *points, int idx, int amplified, const float *vals)
{
    const TerrainSplineNode *nd = &nodes[idx];
    const TerrainSplinePoint *pt = &points[nd->first];
    float f = vals[nd->typ];
    int i, n = nd->len;
    // findIntervalStart(): the last point at or below the coordinate
    for (i = 0; i < n; i++)
        if (f < pt[i].loc)
            break;
    i--;
    if (i < 0 || i == n-1)
    {   // linearExtend()
        if (i < 0)
            i = 0;
        float v = pt[i].child < 0 ? pt[i].val[amplified] :
            getTerrainSpline(nodes, points, pt[i].child, amplified, vals);
        if (pt[i].der == 0)
            return v;
        return v + pt[i].der * (f - pt[i].loc);
    }
    float g = pt[i].loc;
    float h = pt[i+1].loc;
    float k = (f - g) / (h - g);
    float l = pt[i].der;
    float m = pt[i+1].der;
    float v0 = pt[i].child < 0 ? pt[i].val[amplified] :
        getTerrainSpline(nodes, points, pt[i].child, amplified, vals);
    float v1 = pt[i+1].child < 0 ? pt[i+1].val[amplified] :
        getTerrainSpline(nodes, points, pt[i+1].child, amplified, vals);
    float p = l * (h - g) - (v1 - v0);
    float q = -m * (h - g) + (v1 - v0);
    float a = v0 + k * (v1 - v0);
    float b = p + k * (q - p);
    return a + k * (1.0F - k) * b;
}

float getTerrainFactor(int amplified, const float np_param[4])
{
    return getTerrainSpline(g_factor_nodes, g_factor_points, 0,
        amplified != 0, np_param);
}

float getTerrainJaggedness(int amplified, const float np_param[4])
{
    return getTerrainSpline(g_jaggedness_nodes, g_jaggedness_points, 0,
        amplified != 0, np_param);
}

void initTerrainNoise(TerrainNoise *tn, uint64_t seed)
{
    initSurfaceNoise118(&tn->base, seed);

    // NormalNoise "minecraft:jagged": first octave -16, 16 amplitudes of 1.
    // It is seeded like the climate noises, from the positional random of
    // the world seed with the md5 of its name.
    static const uint64_t md5_octave[16][2] = {
        {0xc613bf766619f992, 0x954753f86691b86a}, // md5 "octave_-16"
        {0x7eee475a921c6cf5, 0xf2bd39426f8da413}, // md5 "octave_-15"
        {0xfc0027cef9683114, 0xb758d3954dcbfdd3}, // md5 "octave_-14"
        {0xd1fc8a05be565eca, 0xdc2a3915cbdda25b}, // md5 "octave_-13"
        {0xb198de63a8012672, 0x7b84cad43ef7b5a8}, // md5 "octave_-12"
        {0x0fd787bfbc403ec3, 0x74a4a31ca21b48b8}, // md5 "octave_-11"
        {0x36d326eed40efeb2, 0x5be9ce18223c636a}, // md5 "octave_-10"
        {0x082fe255f8be6631, 0x4e96119e22dedc81}, // md5 "octave_-9"
        {0x0ef68ec68504005e, 0x48b6bf93a2789640}, // md5 "octave_-8"
        {0xf11268128982754f, 0x257a1d670430b0aa}, // md5 "octave_-7"
        {0xe51c98ce7d1de664, 0x5f9478a733040c45}, // md5 "octave_-6"
        {0x6d7b49e7e429850a, 0x2e3063c622a24777}, // md5 "octave_-5"
        {0xbd90d5377ba1b762, 0xc07317d419a7548d}, // md5 "octave_-4"
        {0x53d39c6752dac858, 0xbcd1c5a80ab65b3e}, // md5 "octave_-3"
        {0xb4a24d7a84e7677b, 0x023ff9668e89b5c4}, // md5 "octave_-2"
        {0xdffa22b534c5f608, 0xb9b67517d3665ca9}, // md5 "octave_-1"
    };
    Xoroshiro xr;
    xSetSeed(&xr, seed);
    uint64_t xlo = xNextLong(&xr);
    uint64_t xhi = xNextLong(&xr);
    xr.lo = xlo ^ 0xf902c0a7c9daa994ULL; // md5 "minecraft:jagged"
    xr.hi = xhi ^ 0x71ecd96a8da5e503ULL;
    int n, i;
    for (n = 0; n < 2; n++)
    {
        OctaveNoise *on = n ? &tn->jagged.octB : &tn->jagged.octA;
        on->octaves = tn->oct + 16*n;
        on->octcnt = 16;
        uint64_t olo = xNextLong(&xr);
        uint64_t ohi = xNextLong(&xr);
        double lacuna = 1.0 / 65536.0;      // 2^-16
        double persist = 32768.0 / 65535.0; // 2^15 / (2^16 - 1)
        for (i = 0; i < 16; i++, lacuna *= 2.0, persist *= 0.5)
        {
            Xoroshiro pxr;
            pxr.lo = olo ^ md5_octave[i][0];
            pxr.hi = ohi ^ md5_octave[i][1];
            xPerlinInit(&on->octaves[i], &pxr);
            on->octaves[i].amplitude = persist;
            on->octaves[i].lacunarity = lacuna;
        }
    }
    // NormalNoise.valueFactor for 16 octaves
    tn->jagged.amplitude = 0.16666666666666666 / (0.1 * (1.0 + 1.0 / 16.0));
}

#if defined(_MSC_VER)
#define TN_THREAD_LOCAL __declspec(thread)
#else
#define TN_THREAD_LOCAL _Thread_local
#endif

const TerrainNoise *getThreadTerrainNoise(uint64_t seed)
{
    static TN_THREAD_LOCAL struct { TerrainNoise tn; uint64_t seed; int valid; } cache;
    if (!cache.valid || cache.seed != seed)
    {
        initTerrainNoise(&cache.tn, seed);
        cache.seed = seed;
        cache.valid = 1;
    }
    return &cache.tn;
}

// BlendedNoise.compute() at a cell corner: block (4 x, 8 k, 4 z). The octave
// coordinates, sums and the smearing are those of the game.
enum { BASE_NOISE_MIN = 1, BASE_NOISE_MAX = 2 };

static inline double baseLimitOctave(const PerlinNoise *oct, int i,
    double d, double e, double f, double o)
{
    return samplePerlinSmeared(&oct[i], d * o, e * o, f * o, 684.412 * o, e * o);
}

double sampleTerrainBaseNoise(const TerrainNoise *tn, int x, int k, int z)
{
    const SurfaceNoise *sn = &tn->base;
    // block x * (684.412 * xz_scale 0.25), block y * (684.412 * y_scale 0.125)
    double d = x * 684.412;
    double e = k * 684.412;
    double f = z * 684.412;
    double g = d / 80.0;
    double h = e / 160.0;
    double i = f / 80.0;
    double ks = 684.412 / 160.0; // smear scale of the main noise
    double vmin = 0, vmax = 0, vmain = 0;
    double o = 1.0;
    int p;
    for (p = 0; p < 8; p++)
    {
        vmain += samplePerlinSmeared(&sn->octmain.octaves[p],
            g * o, h * o, i * o, ks * o, h * o) / o;
        o /= 2.0;
    }
    double q = (vmain / 10.0 + 1.0) / 2.0;
    int usemin = !(q >= 1.0), usemax = !(q <= 0.0);
    o = 1.0;
    for (p = 0; p < 16; p++)
    {
        if (usemin)
            vmin += baseLimitOctave(sn->octmin.octaves, p, d, e, f, o) / o;
        if (usemax)
            vmax += baseLimitOctave(sn->octmax.octaves, p, d, e, f, o) / o;
        o /= 2.0;
    }
    return clampedLerp(q, vmin / 512.0, vmax / 512.0) / 128.0;
}

// PerlinNoise.wrap(): the game keeps the input of each octave within
// +-2^24 (the noise repeats every 2^25, a multiple of its period of 256).
// Without it, the lattice index of the jagged noise's finer octaves leaves
// the range of an int beyond about 2.8 million blocks.
static double wrapNoiseInput(double d)
{
    return d - floor(d / 33554432.0 + 0.5) * 33554432.0;
}

// NormalNoise.getValue() at y 0 with the inputs wrapped like the game
static double sampleDoublePerlinWrapped(const DoublePerlinNoise *dpn, double x, double z)
{
    const double f = 337.0 / 331.0;
    double sum[2] = { 0, 0 };
    int n, i;
    for (n = 0; n < 2; n++)
    {
        const OctaveNoise *on = n ? &dpn->octB : &dpn->octA;
        const double ox = n ? x * f : x, oz = n ? z * f : z;
        for (i = 0; i < on->octcnt; i++)
        {
            const PerlinNoise *p = on->octaves + i;
            const double lf = p->lacunarity;
            sum[n] += p->amplitude * samplePerlin(p, wrapNoiseInput(ox * lf), 0, wrapNoiseInput(oz * lf), 0, 0);
        }
    }
    // first + second, as NormalNoise adds them
    return (sum[0] + sum[1]) * dpn->amplitude;
}

void sampleTerrainColumn(const BiomeNoise *bn, const TerrainNoise *tn,
    int x, int z, uint32_t sample_flags, TerrainColumn *tc)
{
    double px, pz;
    getBiomeNoisePos(bn, x, z, sample_flags, &px, &pz);
    tc->x = x;
    tc->z = z;
    tc->amplified = bn->amplified != 0;
    tc->c = sampleDoublePerlin(&bn->climate[NP_CONTINENTALNESS], px, 0, pz);
    tc->e = sampleDoublePerlin(&bn->climate[NP_EROSION], px, 0, pz);
    tc->w = sampleDoublePerlin(&bn->climate[NP_WEIRDNESS], px, 0, pz);
    float np_param[] = {
        tc->c, tc->e,
        -3.0F * ( fabsf( fabsf(tc->w) - 0.6666667F ) - 0.33333334F ), tc->w,
    };
    // overworld/offset = -0.50375F + spline; depth = 1 - y / 128 + offset
    tc->base = 1.0 + ((double) -0.50375F + (double) getSpline(bn->sp, np_param));
    tc->factor = getTerrainFactor(tc->amplified, np_param);
    tc->jaggedness = getTerrainJaggedness(tc->amplified, np_param);
    tc->jagged = 0;
    if (tn && tc->jaggedness != 0)
    {   // noise "jagged" with xz_scale 1500 at the block position, y_scale 0
        double j = sampleDoublePerlinWrapped(&tn->jagged,
            x * 4 * 1500.0, z * 4 * 1500.0);
        tc->jagged = tc->jaggedness * (j > 0 ? j : j * 0.5);
    }
}

// sloped_cheese without the base 3D noise
static inline double terrainSlope(const TerrainColumn *tc, int k)
{
    double depth = tc->base - k * 8 / 128.0;
    double s = (depth + tc->jagged) * tc->factor;
    return 4.0 * (s > 0 ? s : s * 0.25);
}

// The slides of final_density at a cell corner, as weights:
// value = sl[2] + sl[1] * (-sl[2] + (-0.078125 + sl[0] * (0.078125 + v)))
static inline void terrainSlides(int amplified, int k, double sl[3])
{
    int y = k * 8;
    int ytop = amplified ? 304 : 240;
    double gt = 1.0 - (y - ytop) / 16.0;
    double gb = (y + 64) / 24.0;
    sl[0] = gt < 0 ? 0 : gt > 1 ? 1 : gt;
    sl[1] = gb < 0 ? 0 : gb > 1 ? 1 : gb;
    sl[2] = amplified ? 0.4 : 0.1171875;
}

// From sloped_cheese to the argument of "interpolated", without caves.
static inline double terrainFinal(double v, const double sl[3])
{
    if (!(v < 1.5625))
    {   // The cave branch of the range_choice, where every cave noise is 0:
        // 4 * cave_layer^2 + clamp(0.27 + cave_cheese, -1, 1)
        //   + clamp(1.5 - 0.64 * sloped_cheese, 0, 0.5)
        double t = 1.5 - 0.64 * v;
        v = 0.27 + (t < 0 ? 0 : t > 0.5 ? 0.5 : t);
    }
    v = -0.078125 + sl[0] * (0.078125 + v);
    return sl[2] + sl[1] * (-sl[2] + v);
}

double sampleTerrainDensity(const TerrainColumn *tc, const TerrainNoise *tn, int k)
{
    double sl[3];
    terrainSlides(tc->amplified, k, sl);
    double v = terrainSlope(tc, k) + sampleTerrainBaseNoise(tn, tc->x, k, tc->z);
    return terrainFinal(v, sl);
}

// Bounds on what the limit noise octaves below i can add to a limit noise sum
// (in units of 1 / 65536 of the base 3D noise): an octave is at most
// PERLIN_VALUE_BOUND, or 1.55 where the smearing is active (y scale below 1,
// octaves 10 and up). With the smearing the y offset of the gradients is
// independent of the y weights, so a corner term can reach 1 + max(|ox|, |oz|),
// and the weighted sum of the latter peaks at 0.5353.
static const double g_base_noise_rest[16] = {
#define BNB_LO(i) (PERLIN_VALUE_BOUND * ((1 << (i)) - 1))
#define BNB_HI(i) (PERLIN_VALUE_BOUND * 1023 + 1.55 * ((1 << (i)) - 1024))
    BNB_LO(0), BNB_LO(1), BNB_LO(2), BNB_LO(3), BNB_LO(4), BNB_LO(5),
    BNB_LO(6), BNB_LO(7), BNB_LO(8), BNB_LO(9), BNB_LO(10),
    BNB_HI(11), BNB_HI(12), BNB_HI(13), BNB_HI(14), BNB_HI(15),
#undef BNB_LO
#undef BNB_HI
};

// Is the density at the cell corner k positive? The base 3D noise lies
// between its two limit noises, whose octaves are summed from the largest
// down until the sign is certain; only corners close to the surface need the
// full noise. In that case *val gets the density and *known is set.
static int terrainCornerSolid(const TerrainColumn *tc, const TerrainNoise *tn,
    int k, double *val, int *known)
{
    double sl[3];
    terrainSlides(tc->amplified, k, sl);
    *known = 0;
    if (sl[1] <= 0)
        return 1; // the bottom slide ends at its (positive) target
    if (sl[0] <= 0)
        return 0; // the top slide ends at -0.078125
    // positive iff sloped_cheese > thr (the cave branch is positive and lies
    // above every threshold)
    double thr = (0.078125 + sl[2] - sl[2] / sl[1]) / sl[0] - 0.078125;
    double slope = terrainSlope(tc, k);
    double a = slope - thr;
    const SurfaceNoise *sn = &tn->base;
    double d = tc->x * 684.412;
    double e = k * 684.412;
    double f = tc->z * 684.412;
    double vmin = 0, vmax = 0;
    const double eps = 1e-9;
    int i;
    for (i = 15; i >= 8; i--)
    {
        double o = 1.0 / (1 << i);
        vmin += baseLimitOctave(sn->octmin.octaves, i, d, e, f, o) * (1 << i);
        vmax += baseLimitOctave(sn->octmax.octaves, i, d, e, f, o) * (1 << i);
        double rest = g_base_noise_rest[i];
        double hi = (vmin > vmax ? vmin : vmax) + rest;
        double lo = (vmin < vmax ? vmin : vmax) - rest;
        if (a + hi * (1.0 / 65536.0) < -eps)
            return 0;
        if (a + lo * (1.0 / 65536.0) > eps)
            return 1;
    }
    // The full noise as in sampleTerrainBaseNoise(), with the sums above.
    // (The limit noises are summed in the opposite order here, which only
    // differs in the last bits.)
    double g = d / 80.0;
    double h = e / 160.0;
    double j = f / 80.0;
    double ks = 684.412 / 160.0;
    double vmain = 0;
    double o = 1.0;
    for (i = 0; i < 8; i++)
    {
        vmain += samplePerlinSmeared(&sn->octmain.octaves[i],
            g * o, h * o, j * o, ks * o, h * o) / o;
        o /= 2.0;
    }
    double q = (vmain / 10.0 + 1.0) / 2.0;
    int usemin = !(q >= 1.0), usemax = !(q <= 0.0);
    for (i = 7; i >= 0; i--)
    {
        o = 1.0 / (1 << i);
        if (usemin)
            vmin += baseLimitOctave(sn->octmin.octaves, i, d, e, f, o) * (1 << i);
        if (usemax)
            vmax += baseLimitOctave(sn->octmax.octaves, i, d, e, f, o) * (1 << i);
    }
    double n = clampedLerp(q, vmin / 512.0, vmax / 512.0) / 128.0;
    *val = terrainFinal(slope + n, sl);
    *known = 1;
    return *val > 0;
}

// The highest cell corner of the column with a positive density, and the
// densities there and at the corner above.
static int terrainColumnTop(const TerrainColumn *tc, const TerrainNoise *tn,
    double *v0, double *v1)
{
    int k = TERRAIN_K_MAX, known = 0, known1 = 0;
    double v = 0, vabove = 0;
    // Above the depth-zero level sloped_cheese is depth * factor + noise, and
    // the noise is at most 1.5422 (the bounds above), so the corners above
    // 16 * (base + jagged + 1.5422 / factor) are empty. (Not for the corners
    // of the bottom slide, which are solid for negative values as well.)
    if (tc->factor > 1e-3)
    {
        double kb = floor(16.0 * (tc->base + tc->jagged + 1.5425 / tc->factor));
        if (kb < -5)
            kb = -5;
        if (kb < k)
            k = (int) kb;
    }
    for (;;)
    {
        if (terrainCornerSolid(tc, tn, k, &v, &known))
            break;
        vabove = v;
        known1 = known;
        k--; // ends at TERRAIN_K_MIN, which is always solid
    }
    *v0 = known ? v : sampleTerrainDensity(tc, tn, k);
    *v1 = known1 ? vabove : sampleTerrainDensity(tc, tn, k+1);
    return k;
}

double sampleTerrainSurface(const BiomeNoise *bn, const TerrainNoise *tn,
    int x, int z, uint32_t sample_flags)
{
    TerrainColumn tc;
    sampleTerrainColumn(bn, tn, x, z, sample_flags, &tc);
    double v0, v1;
    int k = terrainColumnTop(&tc, tn, &v0, &v1);
    if (!(v0 > 0))
        return k * 8.0;
    if (v1 > 0)
        v1 = 0;
    return k * 8.0 + 8.0 * v0 / (v0 - v1);
}

int getTerrainHeightAt(const BiomeNoise *bn, const TerrainNoise *tn,
    int blockX, int blockZ)
{
    int qx = blockX >> 2, qz = blockZ >> 2;
    double fx = (blockX & 3) / 4.0, fz = (blockZ & 3) / 4.0;
    TerrainColumn tc[4];
    double v0[4], v1[4];
    int used[4] = { 1, fx != 0, fz != 0, fx != 0 && fz != 0 };
    int i, k, kmax = TERRAIN_K_MIN;
    for (i = 0; i < 4; i++)
    {
        v0[i] = v1[i] = 0;
        if (!used[i])
            continue;
        sampleTerrainColumn(bn, tn, qx + (i & 1), qz + (i >> 1), 0, &tc[i]);
        k = terrainColumnTop(&tc[i], tn, &v0[i], &v1[i]);
        if (k > kmax)
            kmax = k;
    }
    // above the highest solid corner of the columns everything is empty; from
    // there down, the first cell with a solid block
    for (k = kmax; k >= TERRAIN_K_MIN; k--)
    {
        for (i = 0; i < 4; i++)
        {
            if (!used[i])
                continue;
            v0[i] = sampleTerrainDensity(&tc[i], tn, k);
            v1[i] = k < TERRAIN_K_MAX ? sampleTerrainDensity(&tc[i], tn, k+1) : 0;
        }
        int yb;
        for (yb = 7; yb >= 0; yb--)
        {   // NoiseInterpolator: y, then x, then z
            double ty = yb / 8.0;
            double n00 = lerp(ty, v0[0], v1[0]);
            double n10 = lerp(ty, v0[1], v1[1]);
            double n01 = lerp(ty, v0[2], v1[2]);
            double n11 = lerp(ty, v0[3], v1[3]);
            double n = lerp(fz, lerp(fx, n00, n10), lerp(fx, n01, n11));
            if (n > 0)
                return k * 8 + yb + 1;
        }
    }
    return -64;
}

// Note: Climate noise is sampled at a 1:1 scale.
int sampleBiomeNoiseBeta(const BiomeNoiseBeta *bnb, int64_t *np, double *nv,
    int x, int z)
{
    if (bnb->nptype >= 0 && np)
        memset(np, 0, 2*sizeof(*np));
    double t, h, f;
    f = sampleOctaveBeta17Biome(&bnb->climate[2], x, z) * 1.1 + 0.5;

    t = (sampleOctaveBeta17Biome(&bnb->climate[0], x, z) *
        0.15 + 0.7) * 0.99 + f * 0.01;
    t = 1 - (1 - t) * (1 - t);
    t = (t < 0) ? 0 : t;
    t = (t > 1) ? 1 : t;
    if (bnb->nptype == NP_TEMPERATURE)
        return (int64_t) (10000.0F * t);

    h = (sampleOctaveBeta17Biome(&bnb->climate[1], x, z) *
        0.15 + 0.5) * 0.998 + f * 0.002;
    h = (h < 0) ? 0 : h;
    h = (h > 1) ? 1 : h;
    if (bnb->nptype == NP_HUMIDITY)
        return (int64_t) (10000.0F * h * t);

    if (nv)
    {
        nv[0] = t;
        nv[1] = h;
    }
    return getOldBetaBiome((float) t, (float) h);
}


int getOldBetaBiome(float t, float h)
{
    static const uint8_t biome_table_beta_1_7[64*64] = 
    {
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,1,1,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,1,1,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        6,6,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,0,0,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,
        9,9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,
        9,9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,
        9,9,9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,
        9,9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,
        9,9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,
        9,9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,
        9,9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,
        9,9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,
        9,9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,
        9,9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,
        9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,
        9,9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,
        9,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,2,2,2,2,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,2,2,2,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,2,2,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,2,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,2,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,2,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,2,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,2,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,2,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,7,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,7,8,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,2,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,8,8,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,4,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,8,8,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,2,4,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,8,8,
        5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,4,4,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,8,8,
        5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        2,4,4,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,8,8,
        5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
        4,4,4,4,4,4,4,4,4,4,4,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,8,8,
    };
    static const int bmap[] = {
        plains, desert, forest, taiga, swamp, snowy_tundra, savanna,
        seasonal_forest, rainforest, shrubland
    };
    int idx = (int)(t * 63) + (int)(h * 63) * 64;
    return bmap[ biome_table_beta_1_7[idx] ];
}


static
uint64_t get_np_dist(const uint64_t np[6], const BiomeTree *bt, int idx)
{
    uint64_t ds = 0, node = bt->nodes[idx];
    uint64_t a, b, d;
    uint32_t i;

    for (i = 0; i < 6; i++)
    {
        idx = (node >> 8*i) & 0xFF;
        a = np[i] - bt->param[2*idx + 1];
        b = bt->param[2*idx + 0] - np[i];
        d = (int64_t)a > 0 ? a : (int64_t)b > 0 ? b : 0;
        d = d * d;
        ds += d;
    }
    return ds;
}

static
int get_resulting_node(const uint64_t np[6], const BiomeTree *bt, int idx,
    int alt, uint64_t ds, int depth)
{
    if (bt->steps[depth] == 0)
        return idx;
    uint32_t step;
    do
    {
        step = bt->steps[depth];
        depth++;
    }
    while (idx+step >= bt->len);

    uint64_t node = bt->nodes[idx];
    uint16_t inner = node >> 48;

    int leaf = alt;
    uint32_t i, n;

    for (i = 0, n = bt->order; i < n; i++)
    {
        uint64_t ds_inner = get_np_dist(np, bt, inner);
        if (ds_inner < ds)
        {
            int leaf2 = get_resulting_node(np, bt, inner, leaf, ds, depth);
            uint64_t ds_leaf2;
            if (inner == leaf2)
                ds_leaf2 = ds_inner;
            else
                ds_leaf2 = get_np_dist(np, bt, leaf2);
            if (ds_leaf2 < ds)
            {
                ds = ds_leaf2;
                leaf = leaf2;
            }
        }

        inner += step;
        if (inner >= bt->len)
            break;
    }

    return leaf;
}

// Table driven variant of the nearest neighbour search. A lookup visits about
// 150 nodes, but a tree only has about 150 distinct (dimension, interval)
// pairs. So the squared distances of the point to those intervals are
// computed once per lookup, and the distance of a node is the sum of six
// table entries. The integer arithmetic is the same as in get_np_dist(), so
// the search is exactly the same.
#if defined(_MSC_VER)
#define BT_THREAD_LOCAL __declspec(thread)
#else
#define BT_THREAD_LOCAL _Thread_local
#endif

typedef struct
{
    const BiomeTree *bt;
    int last; // leaf of the previous lookup in this thread, or -1
    uint16_t cnt[6];
    uint8_t idx[6][256];
} BiomeTreeDims;

static BiomeTreeDims *get_tree_dims(const BiomeTree *bt)
{
    enum { NTREES = 8 };
    static BT_THREAD_LOCAL BiomeTreeDims dims[NTREES];
    int t;
    for (t = 0; t < NTREES && dims[t].bt; t++)
    {
        if (dims[t].bt == bt)
            return &dims[t];
    }
    if (t == NTREES)
        return NULL;

    BiomeTreeDims *bd = &dims[t];
    uint8_t seen[6][256];
    memset(seen, 0, sizeof(seen));
    memset(bd->cnt, 0, sizeof(bd->cnt));
    uint32_t n, i;
    for (n = 0; n < bt->len; n++)
    {
        uint64_t node = bt->nodes[n];
        for (i = 0; i < 6; i++)
        {
            uint8_t k = (node >> 8*i) & 0xFF;
            if (!seen[i][k])
            {
                seen[i][k] = 1;
                bd->idx[i][bd->cnt[i]++] = k;
            }
        }
    }
    bd->bt = bt;
    bd->last = -1;
    return bd;
}

typedef struct
{
    uint64_t d[6][256];
} NodeDistTable;

static void init_np_table(NodeDistTable *tab, const uint64_t np[6],
    const BiomeTree *bt, const BiomeTreeDims *bd)
{
    uint32_t i, j;
    for (i = 0; i < 6; i++)
    {
        for (j = 0; j < bd->cnt[i]; j++)
        {
            int idx = bd->idx[i][j];
            uint64_t a, b, d;
            a = np[i] - bt->param[2*idx + 1];
            b = bt->param[2*idx + 0] - np[i];
            d = (int64_t)a > 0 ? a : (int64_t)b > 0 ? b : 0;
            tab->d[i][idx] = d * d;
        }
    }
}

static inline uint64_t get_np_dist_tab(const NodeDistTable *tab,
    const BiomeTree *bt, int idx)
{
    uint64_t node = bt->nodes[idx];
    return  tab->d[0][(node >>  0) & 0xFF] +
            tab->d[1][(node >>  8) & 0xFF] +
            tab->d[2][(node >> 16) & 0xFF] +
            tab->d[3][(node >> 24) & 0xFF] +
            tab->d[4][(node >> 32) & 0xFF] +
            tab->d[5][(node >> 40) & 0xFF];
}

static
int get_resulting_node_tab(const NodeDistTable *tab, const BiomeTree *bt, int idx,
    int alt, uint64_t ds, int depth)
{
    if (bt->steps[depth] == 0)
        return idx;
    uint32_t step;
    do
    {
        step = bt->steps[depth];
        depth++;
    }
    while (idx+step >= bt->len);

    uint64_t node = bt->nodes[idx];
    uint16_t inner = node >> 48;

    int leaf = alt;
    uint32_t i, n;

    for (i = 0, n = bt->order; i < n; i++)
    {
        uint64_t ds_inner = get_np_dist_tab(tab, bt, inner);
        if (ds_inner < ds)
        {
            int leaf2 = get_resulting_node_tab(tab, bt, inner, leaf, ds, depth);
            // An unchanged leaf is no improvement. (Without this test a bound
            // above the distance of the current leaf would be lowered to it.)
            if (leaf2 != leaf)
            {
                uint64_t ds_leaf2;
                if (inner == leaf2)
                    ds_leaf2 = ds_inner;
                else
                    ds_leaf2 = get_np_dist_tab(tab, bt, leaf2);
                if (ds_leaf2 < ds)
                {
                    ds = ds_leaf2;
                    leaf = leaf2;
                }
            }
        }

        inner += step;
        if (inner >= bt->len)
            break;
    }

    return leaf;
}

static const BiomeTree g_btree18 = {
    btree18_steps, &btree18_param[0][0], btree18_nodes, btree18_order,
    sizeof(btree18_nodes) / sizeof(uint64_t)
};
static const BiomeTree g_btree192 = {
    btree192_steps, &btree192_param[0][0], btree192_nodes, btree192_order,
    sizeof(btree192_nodes) / sizeof(uint64_t)
};
static const BiomeTree g_btree19 = {
    btree19_steps, &btree19_param[0][0], btree19_nodes, btree19_order,
    sizeof(btree19_nodes) / sizeof(uint64_t)
};
static const BiomeTree g_btree20 = {
    btree20_steps, &btree20_param[0][0], btree20_nodes, btree20_order,
    sizeof(btree20_nodes) / sizeof(uint64_t)
};
static const BiomeTree g_btree21wd = {
    btree21wd_steps, &btree21wd_param[0][0], btree21wd_nodes, btree21wd_order,
    sizeof(btree21wd_nodes) / sizeof(uint64_t)
};


// The biome parameter tree of a version.
static const BiomeTree *getBiomeTree(int mc)
{
    // (26.4 looks up its biomes in the game's tree, see gameTreeBiome(), and
    // has no analyses of the parameter boxes yet)
    if (mc >= MC_1_21_4)
        return &g_btree21wd;
    if (mc >= MC_1_20_6)
        return &g_btree20;
    if (mc >= MC_1_19_4)
        return &g_btree19;
    if (mc >= MC_1_19_2)
        return &g_btree192;
    return &g_btree18;
}

static int is_21_5_pale_garden_point(const BiomeTree *bt, int idx)
{
    // 1.21.5 changed ten existing negative-weirdness Dark Forest parameter
    // points into Pale Garden points (each occurs at depth 0 and 1).
    static const int32_t changed[10][5] = {
        {3000, -7799, -3750, -10000, -9333},
        {3000, -3750, -2225, -10000, -9333},
        { 300, -3750, -2225,  -9333, -7666},
        {3000, -2225,   500,  -9333, -7666},
        { 300, -3750, -2225,  -7666, -5666},
        {3000, -2225,   500,  -7666, -5666},
        { 300, -3750, -2225,  -5666, -4000},
        {3000, -2225,   500,  -5666, -4000},
        {3000, -7799, -3750,  -4000, -2666},
        {3000, -3750, -2225,  -4000, -2666},
    };
    uint64_t node = bt->nodes[idx];
    const int32_t *range[6];
    for (int i = 0; i < 6; i++)
        range[i] = &bt->param[2 * ((node >> (8*i)) & 0xFF)];

    if (range[0][0] != -1500 || range[0][1] != 2000 ||
        range[1][0] !=  3000 || range[1][1] != 10000 ||
        range[2][1] != 10000 ||
        !((range[4][0] == 0 && range[4][1] == 0) ||
          (range[4][0] == 10000 && range[4][1] == 10000)))
        return 0;

    for (int i = 0; i < 10; i++)
    {
        if (range[2][0] == changed[i][0] &&
            range[3][0] == changed[i][1] && range[3][1] == changed[i][2] &&
            range[5][0] == changed[i][3] && range[5][1] == changed[i][4])
            return 1;
    }
    return 0;
}

static int is_26_3_dappled_forest_point(const BiomeTree *bt, int idx)
{
    // 26.3 Pre-Release 2 relabels 46 existing Plains parameter points (at
    // both depth 0 and 1) as Dappled Forest. The official generated biome
    // parameter report shows that they are exactly this cold/dry interval on
    // the non-negative weirdness side of the existing 1.21.4 R-tree.
    uint64_t node = bt->nodes[idx];
    const int32_t *range[6];
    for (int i = 0; i < 6; i++)
        range[i] = &bt->param[2 * ((node >> (8*i)) & 0xFF)];

    return range[0][0] == -4500 && range[0][1] == -1500 &&
           range[1][0] == -10000 && range[1][1] == -3500 &&
           range[5][0] >= -500;
}

// The climate R-tree of the game itself (docs/gametree.py): from 26.4 the
// biome of a climate is looked up in it, so that exact ties between points
// resolve in the game's order. (The engine's own trees keep the 1.21.4 order
// of 6 children per node; 26.3 and 26.4 build theirs with 19, and in 26.4,
// with its extra points, that changed the stronghold search's pick among
// ties for about 5 % of the strongholds.) The analyses of the parameter boxes
// keep using getBiomeTree().
// 26.4 also measures the parameter ranges half-open (Climate.Parameter.
// distance(): target - max + 1 above the range), for leaves and inner nodes
// alike; the table holds max - 1 as the upper bound (docs/gametree.py).
typedef struct
{
    const int16_t (*box)[12];   // t, h, c, e, d, w as lo, hi (hi: the game's upper bound - 1)
    const uint16_t (*link)[2];  // inner: first child, count; leaf: biome, 0
} GameTree;

static const GameTree g_gtree264 = { gtree264_box, gtree264_link };

static inline uint64_t gt_dist(const GameTree *t, int n, const int64_t tg[6])
{
    const int16_t *b = t->box[n];
    uint64_t s = 0;
    int d;
    for (d = 0; d < 6; d++)
    {
        int64_t a = tg[d] - b[2*d+1];
        int64_t c = b[2*d] - tg[d];
        int64_t v = a > 0 ? a : c > 0 ? c : 0;
        s += (uint64_t) (v * v);
    }
    return s;
}

// Climate.RTree.SubTree.search(): a child replaces the best leaf only if it
// is strictly nearer, so the first leaf of the smallest distance (in the
// order of the tree) wins, or the leaf the search started from.
static void gt_search(const GameTree *t, int node, const int64_t tg[6],
    int *best, uint64_t *bestDist)
{
    int c = t->link[node][0], end = c + t->link[node][1];
    for (; c < end; c++)
    {
        uint64_t m = gt_dist(t, c, tg);
        if (*bestDist <= m)
            continue;
        if (t->link[c][1] == 0)
        {
            *best = c;
            *bestDist = m;
        }
        else
        {
            gt_search(t, c, tg, best, bestDist);
        }
    }
}

// The biome of a climate in the game's tree. With @dat the search starts
// from the leaf of the previous lookup (the game's "last result", 0: none)
// and stores the leaf it found; without, it is a search without history.
static int gameTreeBiome(const GameTree *t, const uint64_t np[6], uint64_t *dat)
{
    int64_t tg[6];
    int i;
    for (i = 0; i < 6; i++)
        tg[i] = (int64_t) np[i];
    int best = -1;
    uint64_t bestDist = UINT64_MAX;
    if (dat)
    {
        if (*dat > 0)
        {
            best = (int) *dat;
            bestDist = gt_dist(t, best, tg);
        }
        if (bestDist != 0)
            gt_search(t, 0, tg, &best, &bestDist);
        *dat = (uint64_t) best;
    }
    else
    {   // A search without history finds the first leaf of the smallest
        // distance; the leaf of this thread's previous lookup only bounds the
        // search (its distance + 1), which prunes more and finds the same.
        static BT_THREAD_LOCAL int hint = -1;
        static BT_THREAD_LOCAL const GameTree *hintTree = NULL;
        if (hintTree == t && hint > 0)
            bestDist = gt_dist(t, hint, tg) + 1;
        gt_search(t, 0, tg, &best, &bestDist);
        hint = best;
        hintTree = t;
    }
    return t->link[best][0];
}

// The biome of a leaf of the parameter tree (before Sulfur Caves).
static int getLeafBiome(int mc, const BiomeTree *bt, int idx)
{
    int biome = (bt->nodes[idx] >> 48) & 0xFF;

    if (mc >= MC_1_21_5 && biome == dark_forest &&
        is_21_5_pale_garden_point(bt, idx))
        biome = pale_garden;

    if (mc >= MC_26_3 && biome == plains &&
        is_26_3_dappled_forest_point(bt, idx))
        biome = dappled_forest;

    return biome;
}

ATTR(hot, flatten)
int climateToBiome(int mc, const uint64_t np[6], uint64_t *dat)
{
    if (mc >= MC_26_4)
        return gameTreeBiome(&g_gtree264, np, dat);

    const BiomeTree *bt = getBiomeTree(mc);
    int idx;

    BiomeTreeDims *bd = get_tree_dims(bt);
    if (bd)
    {
        NodeDistTable tab;
        init_np_table(&tab, np, bt, bd);
        if (dat)
        {
            int alt = (int) *dat;
            uint64_t ds = get_np_dist_tab(&tab, bt, alt);
            idx = get_resulting_node_tab(&tab, bt, 0, alt, ds, 0);
            *dat = (uint64_t) idx;
        }
        else
        {
            // The search returns the first leaf of minimal distance (in
            // search order) among the leaves closer than its start bound. The
            // leaf of the previous lookup bounds that distance, so starting
            // from its distance + 1 prunes more and finds the same leaf. The
            // root (0) serves as the start leaf: it is never returned.
            uint64_t ds = (uint64_t) -1;
            if (bd->last >= 0)
                ds = get_np_dist_tab(&tab, bt, bd->last) + 1;
            idx = get_resulting_node_tab(&tab, bt, 0, 0, ds, 0);
            bd->last = idx;
        }
    }
    else if (dat)
    {
        int alt = (int) *dat;
        uint64_t ds = get_np_dist(np, bt, alt);
        idx = get_resulting_node(np, bt, 0, alt, ds, 0);
        *dat = (uint64_t) idx;
    }
    else
    {
        idx = get_resulting_node(np, bt, 0, 0, -1, 0);
    }

    int biome = getLeafBiome(mc, bt, idx);

    if (mc >= MC_26_2)
    {
        // 26.2 adds one climate parameter point for Sulfur Caves. Keeping the
        // existing 1.21.4 R-tree and comparing this point with its winner is
        // equivalent to inserting the point into Minecraft's nearest-neighbour
        // search. Values are the exact stable 26.2 OverworldBiomeBuilder ranges.
        static const int32_t sulfur[6][2] = {
            {-10000, 10000}, // temperature
            {-10000, 10000}, // humidity
            { -1900,  5500}, // continentalness: coast through inland
            {  4500, 10000}, // erosion
            {  2000,  9000}, // underground depth
            {-11000, -8500}, // weirdness
        };
        uint64_t ds = 0;
        for (int i = 0; i < 6; i++)
        {
            int64_t p = (int64_t) np[i];
            int64_t d = p > sulfur[i][1] ? p - sulfur[i][1] :
                        p < sulfur[i][0] ? sulfur[i][0] - p : 0;
            ds += (uint64_t) (d * d);
        }
        uint64_t winner_ds = get_np_dist(np, bt, idx);
        // Sulfur Caves is inserted immediately before Deep Dark in Mojang's
        // list, so it also wins an exact tie against that later point.
        if (ds < winner_ds || (ds == winner_ds && biome == deep_dark))
            biome = sulfur_caves;
    }

    return biome;
}


void setClimateParaSeed(BiomeNoise *bn, uint64_t seed, int large, int nptype, int nmax)
{
    Xoroshiro pxr;
    xSetSeed(&pxr, seed);
    uint64_t xlo = xNextLong(&pxr);
    uint64_t xhi = xNextLong(&pxr);
    PerlinJob jobs[sizeof(bn->oct) / sizeof(*bn->oct)];
    int njobs = 0;
    if (nptype == NP_DEPTH)
    {
        int n = 0;
        n += init_climate_seed(bn->climate + NP_CONTINENTALNESS,
            bn->oct + n, xlo, xhi, large,    NP_CONTINENTALNESS, nmax, jobs, &njobs);
        n += init_climate_seed(bn->climate + NP_EROSION,
            bn->oct + n, xlo, xhi, large,    NP_EROSION, nmax, jobs, &njobs);
        n += init_climate_seed(bn->climate + NP_WEIRDNESS,
            bn->oct + n, xlo, xhi, large,    NP_WEIRDNESS, nmax, jobs, &njobs);
    }
    else
    {
        init_climate_seed(bn->climate + nptype, bn->oct, xlo, xhi, large, nptype, nmax,
            jobs, &njobs);
    }
    xPerlinInitJobs(jobs, njobs);
    bn->nptype = nptype;
}

double sampleClimatePara(const BiomeNoise *bn, int64_t *np, double x, double z)
{
    if (bn->nptype == NP_DEPTH)
    {
        float c, e, w;
        c = sampleDoublePerlin(bn->climate + NP_CONTINENTALNESS, x, 0, z);
        e = sampleDoublePerlin(bn->climate + NP_EROSION, x, 0, z);
        w = sampleDoublePerlin(bn->climate + NP_WEIRDNESS, x, 0, z);

        float np_param[] = {
            c, e, -3.0F * ( fabsf( fabsf(w) - 0.6666667F ) - 0.33333334F ), w,
        };
        double off = getSpline(bn->sp, np_param) + 0.015F;
        int y = 0;
        float d = 1.0 - (y * 4) / 128.0 - 83.0/160.0 + off;
        if (np)
        {
            np[2] = (int64_t)(10000.0F*c);
            np[3] = (int64_t)(10000.0F*e);
            np[4] = (int64_t)(10000.0F*d);
            np[5] = (int64_t)(10000.0F*w);
        }
        return d;
    }
    double p = sampleDoublePerlin(bn->climate + bn->nptype, x, 0, z);
    if (np)
        np[bn->nptype] = (int64_t)(10000.0F*p);
    return p;
}

void genBiomeNoiseChunkSection(const BiomeNoise *bn, int out[4][4][4],
    int cx, int cy, int cz, uint64_t *dat)
{
    uint64_t buf = 0;
    int i, j, k;
    int x4 = cx * 4, y4 = cy * 4, z4 = cz * 4;
    if (dat == NULL)
        dat = &buf;
    if (*dat == 0)
    {   // try to determine the ending point of the last chunk section
        sampleBiomeNoise(bn, NULL, x4+3, y4-1, z4+3, dat, 0);
    }

    // iteration order is important
    for (i = 0; i < 4; ++i) {
        for (j = 0; j < 4; ++j) {
            for (k = 0; k < 4; ++k) {
                out[i][j][k] = sampleBiomeNoise(bn, NULL, x4+i, y4+j, z4+k, dat, 0);
            }
        }
    }
}

static void genBiomeNoise3D(const BiomeNoise *bn, int *out, Range r, int opt)
{
    uint64_t dat = 0;
    uint64_t *p_dat = opt ? &dat : NULL;
    uint32_t flags = opt ? SAMPLE_NO_SHIFT : 0;
    int i, j, k;
    int *p = out;
    int scale = r.scale > 4 ? r.scale / 4 : 1;
    int mid = scale / 2;

    if (r.sy > 1 && bn->nptype < 0)
    {   // Only the depth varies with y: sample the climate of each column
        // once. The samples keep their order, which matters with the
        // previous-result hint (opt).
        enum { NSTACK = 256 };
        ColumnClimate stack_cc[NSTACK];
        ColumnClimate *cc = stack_cc;
        size_t ncol = (size_t)r.sx * r.sz;
        if (ncol > NSTACK)
            cc = (ColumnClimate*) malloc(ncol * sizeof(*cc));
        if (cc)
        {
            for (j = 0; j < r.sz; j++)
            {
                int zj = (r.z+j)*scale + mid;
                for (i = 0; i < r.sx; i++)
                {
                    int xi = (r.x+i)*scale + mid;
                    sampleColumnClimate(bn, &cc[(size_t)j*r.sx + i], xi, zj, flags);
                }
            }
            for (k = 0; k < r.sy; k++)
            {
                int yk = (r.y+k);
                for (j = 0; j < r.sz; j++)
                {
                    const ColumnClimate *row = cc + (size_t)j*r.sx;
                    for (i = 0; i < r.sx; i++)
                        *p++ = columnBiome(bn, &row[i], yk, NULL, p_dat, flags);
                }
            }
            if (cc != stack_cc)
                free(cc);
            return;
        }
    }

    for (k = 0; k < r.sy; k++)
    {
        int yk = (r.y+k);
        for (j = 0; j < r.sz; j++)
        {
            int zj = (r.z+j)*scale + mid;
            for (i = 0; i < r.sx; i++)
            {
                int xi = (r.x+i)*scale + mid;
                *p = sampleBiomeNoise(bn, NULL, xi, yk, zj, p_dat, flags);
                p++;
            }
        }
    }
}

int genBiomeNoiseScaled(const BiomeNoise *bn, int *out, Range r, uint64_t sha)
{
    if (r.sy == 0)
        r.sy = 1;

    uint64_t siz = (uint64_t)r.sx*r.sy*r.sz;
    int i, j, k;

    if (r.scale == 1)
    {
        Range s = getVoronoiSrcRange(r);
        int *src;
        if (siz > 1)
        {   // the source range is large enough that we can try optimizing
            src = out + siz;
            genBiomeNoise3D(bn, src, s, 0);
        }
        else
        {
            src = NULL;
        }

        int *p = out;
        for (k = 0; k < r.sy; k++)
        {
            for (j = 0; j < r.sz; j++)
            {
                for (i = 0; i < r.sx; i++)
                {
                    int x4, z4, y4;
                    voronoiAccess3D(sha, r.x+i, r.y+k, r.z+j, &x4, &y4, &z4);
                    if (src)
                    {
                        x4 -= s.x; y4 -= s.y; z4 -= s.z;
                        *p = src[(int64_t)y4*s.sx*s.sz + (int64_t)z4*s.sx + x4];
                    }
                    else
                    {
                        *p = sampleBiomeNoise(bn, 0, x4, y4, z4, 0, 0);
                    }
                    p++;
                }
            }
        }
    }
    else
    {
        // There is (was?) an optimization that causes MC-241546, and should
        // not be enabled for accurate results. However, if the scale is higher
        // than 1:4, the accuracy becomes questionable anyway. Furthermore
        // situations that want to use a higher scale are usually better off
        // with a faster, if imperfect, result.
        genBiomeNoise3D(bn, out, r, r.scale > 4);
    }
    return 0;
}

static void genColumnNoise(const SurfaceNoiseBeta *snb, SeaLevelColumnNoiseBeta *dest,
    double cx, double cz, double lacmin)
{
    dest->contASample = sampleOctaveAmp(&snb->octcontA, cx, 0, cz, 0, 0, 1);
    dest->contBSample = sampleOctaveAmp(&snb->octcontB, cx, 0, cz, 0, 0, 1);
    sampleOctaveBeta17Terrain(&snb->octmin, dest->minSample, cx, cz, 0, lacmin);
    sampleOctaveBeta17Terrain(&snb->octmax, dest->maxSample, cx, cz, 0, lacmin);
    sampleOctaveBeta17Terrain(&snb->octmain, dest->mainSample, cx, cz, 1, lacmin);
}

static void processColumnNoise(double *out, const SeaLevelColumnNoiseBeta *src,
    const double climate[2])
{
    double humi = 1 - climate[0] * climate[1];
    humi *= humi;
    humi *= humi;
    humi = 1 - humi;
    double contA = (src->contASample + 256) / 512 * humi;
    contA = (contA > 1) ? 1.0 : contA;
    double contB = src->contBSample / 8000;
    if (contB < 0)
        contB = -contB * 0.3;
    contB = contB*3-2;
    if (contB < 0)
    {
        contB /= 2;
        contB = (contB < -1) ? -1.0 / 1.4 / 2 : contB / 1.4 / 2;
        contA = 0;
    }
    else
    {
        contB = (contB > 1) ? 1.0/8 : contB/8;
    }
    contA = (contA < 0) ? 0.5 : contA+0.5;
    contB = (contB * 17.0) / 16;
    contB = 17.0 / 2 + contB * 4;
    const double *low = src->minSample;
    const double *high = src->maxSample;
    const double *selector = src->mainSample;
    int i;
    for (i = 0; i <= 1; i++)
    {
        double chooseLHS;
        double procCont = ((i + 7 - contB) * 12) / contA;
        procCont = (procCont < 0) ? procCont*4 : procCont;
        double lSample = low[i] / 512;
        double hSample = high[i] / 512;
        double sSample = (selector[i] / 10 + 1) / 2;
        chooseLHS = (sSample < 0.0) ? lSample : (sSample > 1) ? hSample :
            lSample + (hSample - lSample) * sSample;
        chooseLHS -= procCont;
        out[i] = chooseLHS;
    }
}

static double lerp4(
    const double a[2], const double b[2], const double c[2], const double d[2],
    double dy, double dx, double dz)
{
    double b00 = a[0] + (a[1] - a[0]) * dy;
    double b01 = b[0] + (b[1] - b[0]) * dy;
    double b10 = c[0] + (c[1] - c[0]) * dy;
    double b11 = d[0] + (d[1] - d[0]) * dy;
    double b0 = b00 + (b10 - b00) * dz;
    double b1 = b01 + (b11 - b01) * dz;
    return b0 + (b1 - b0) * dx;
}

double approxSurfaceBeta(const BiomeNoiseBeta *bnb, const SurfaceNoiseBeta *snb,
    int x, int z)
{
    // TODO: sample vertically to get a more accurate height value
    double climate[2];
    sampleBiomeNoiseBeta(bnb, NULL, climate, x, z);
    double cols[2];
    SeaLevelColumnNoiseBeta colNoise;
    genColumnNoise(snb, &colNoise, x*0.25, z*0.25, 0);
    processColumnNoise(cols, &colNoise, climate);
    return 63 + (cols[0]*0.125 + cols[1]*0.875) * 0.5;
}

int genBiomeNoiseBetaScaled(const BiomeNoiseBeta *bnb,
    const SurfaceNoiseBeta *snb, int *out, Range r)
{
    if (!snb || r.scale >= 4)
    {
        int i, j;
        int mid = r.scale >> 1;
        for (j = 0; j < r.sz; j++)
        {
            int z = (r.z+j)*r.scale + mid;
            for (i = 0; i < r.sx; i++)
            {
                double climate[2];
                int x = (r.x+i)*r.scale + mid;
                int id = sampleBiomeNoiseBeta(bnb, NULL, climate, x, z);

                if (snb)
                {
                    double cols[2];
                    SeaLevelColumnNoiseBeta colNoise;
                    genColumnNoise(snb, &colNoise, x*0.25, z*0.25, 4.0/r.scale);
                    processColumnNoise(cols, &colNoise, climate);
                    if (cols[0]*0.125 + cols[1]*0.875 <= 0)
                        id = (climate[0] < 0.5) ? frozen_ocean : ocean;
                }
                out[(int64_t)j*r.sx + i] = id;
            }
        }
        return 0;
    }

    int cellwidth = r.scale >> 1;
    int cx1 = r.x >> (2 >> cellwidth);
    int cz1 = r.z >> (2 >> cellwidth);
    int cx2 = cx1 + (r.sx >> (2 >> cellwidth)) + 1;
    int cz2 = cz1 + (r.sz >> (2 >> cellwidth)) + 1;
    int steps = 4 >> cellwidth;
    int minDim, maxDim;
    if (cx2-cx1 > cz2-cz1) {
        maxDim = cx2-cx1;
        minDim = cz2-cz1;
    } else {
        maxDim = cz2-cz1;
        minDim = cx2-cx1;
    }
    int bufLen = minDim * 2 + 1;

    int i, j, x, z, cx, cz;
    int xStart = cx1;
    int zStart = cz1;
    int idx = 0;
    SeaLevelColumnNoiseBeta *buf = (SeaLevelColumnNoiseBeta*) (out + (int64_t)r.sx * r.sz);
    SeaLevelColumnNoiseBeta *colNoise;
    double cols[8];
    double climate[2];
    static const int off[] = { 1, 4, 7, 10, 13 };

    // Diagonal traversal of range region, in order to minimize size of saved
    // column noise buffer
    int stripe;
    for (stripe = 0; stripe < maxDim + minDim - 1; stripe++)
    {
        cx = xStart;
        cz = zStart;
        while (cx < cx2 && cz >= cz1)
        {
            int csx = (cx * 4) & ~15; // start of chunk coordinates
            int csz = (cz * 4) & ~15;
            int ci = cx & 3;
            int cj = cz & 3;

            colNoise = &buf[idx];
            if (stripe == 0)
                genColumnNoise(snb, colNoise, cx, cz, 0);
            sampleBiomeNoiseBeta(bnb, NULL, climate, csx+off[ci], csz+off[cj]);
            processColumnNoise(&cols[0], colNoise, climate);

            colNoise = &buf[(idx + minDim + 1) % bufLen];
            if (cz == cz1)
                genColumnNoise(snb, colNoise, cx+1, cz, 0);
            sampleBiomeNoiseBeta(bnb, NULL, climate, csx+off[ci+1], csz+off[cj]);
            processColumnNoise(&cols[2], colNoise, climate);

            colNoise = &buf[(idx + minDim) % bufLen];
            if (cx == cx1)
                genColumnNoise(snb, colNoise, cx, cz+1, 0);
            sampleBiomeNoiseBeta(bnb, NULL, climate, csx+off[ci], csz+off[cj+1]);
            processColumnNoise(&cols[4], colNoise, climate);

            colNoise = &buf[idx];
            genColumnNoise(snb, colNoise, cx+1, cz+1, 0);
            sampleBiomeNoiseBeta(bnb, NULL, climate, csx+off[ci+1], csz+off[cj+1]);
            processColumnNoise(&cols[6], colNoise, climate);

            // scale=1: cellwidth=0, steps=4
            // scale=4: cellwidth=2, steps=1
            for (j = 0; j < steps; j++)
            {
                z = cz * steps + j;
                if (z < r.z || z >= r.z + r.sz)
                    continue;
                for (i = 0; i < steps; i++)
                {
                    x = cx * steps + i;
                    if (x < r.x || x >= r.x + r.sx)
                        continue;
                    int mid = r.scale >> 1;
                    int bx = x * r.scale + mid;
                    int bz = z * r.scale + mid;
                    int id = sampleBiomeNoiseBeta(bnb, NULL, climate, bx, bz);
                    double dx = (bx & 3) * 0.25;
                    double dz = (bz & 3) * 0.25;
                    if (lerp4(cols+0, cols+2, cols+4, cols+6, 7./8, dx, dz) <= 0)
                        id = (climate[0] < 0.5) ? frozen_ocean : ocean;
                    out[(int64_t)(z - r.z) * r.sx + (x - r.x)] = id;
                }
            }

            cx++;
            cz--;
            idx = (idx+1) % bufLen;
        }
        if (zStart < cz2-1)
            zStart++;
        else
            xStart++;
        if (stripe+1 < minDim)
            idx = (idx + minDim-stripe-1) % bufLen;
        else if (stripe+1 > maxDim)
            idx = (idx + stripe-maxDim+2) % bufLen;
        else if (xStart > cx1)
            idx = (idx + 1) % bufLen;
    }
    return 0;
}


int getBiomeDepthAndScale(int id, double *depth, double *scale, int *grass)
{
    const int dh = 62; // default height
    double s = 0, d = 0, g = 0;
    switch (id) {
    case ocean:                         s = 0.100; d = -1.000; g = dh; break;
    case plains:                        s = 0.050; d =  0.125; g = dh; break;
    case desert:                        s = 0.050; d =  0.125; g =  0; break;
    case mountains:                     s = 0.500; d =  1.000; g = dh; break;
    case forest:                        s = 0.200; d =  0.100; g = dh; break;
    case taiga:                         s = 0.200; d =  0.200; g = dh; break;
    case swamp:                         s = 0.100; d = -0.200; g = dh; break;
    case river:                         s = 0.000; d = -0.500; g = 60; break;
    case frozen_ocean:                  s = 0.100; d = -1.000; g = dh; break;
    case frozen_river:                  s = 0.000; d = -0.500; g = 60; break;
    case snowy_tundra:                  s = 0.050; d =  0.125; g = dh; break;
    case snowy_mountains:               s = 0.300; d =  0.450; g = dh; break;
    case mushroom_fields:               s = 0.300; d =  0.200; g =  0; break;
    case mushroom_field_shore:          s = 0.025; d =  0.000; g =  0; break;
    case beach:                         s = 0.025; d =  0.000; g = 64; break;
    case desert_hills:                  s = 0.300; d =  0.450; g =  0; break;
    case wooded_hills:                  s = 0.300; d =  0.450; g = dh; break;
    case taiga_hills:                   s = 0.300; d =  0.450; g = dh; break;
    case mountain_edge:                 s = 0.300; d =  0.800; g = dh; break;
    case jungle:                        s = 0.200; d =  0.100; g = dh; break;
    case jungle_hills:                  s = 0.300; d =  0.450; g = dh; break;
    case jungle_edge:                   s = 0.200; d =  0.100; g = dh; break;
    case deep_ocean:                    s = 0.100; d = -1.800; g = dh; break;
    case stone_shore:                   s = 0.800; d =  0.100; g = 64; break;
    case snowy_beach:                   s = 0.025; d =  0.000; g = 64; break;
    case birch_forest:                  s = 0.200; d =  0.100; g = dh; break;
    case birch_forest_hills:            s = 0.300; d =  0.450; g = dh; break;
    case dark_forest:                   s = 0.200; d =  0.100; g = dh; break;
    case snowy_taiga:                   s = 0.200; d =  0.200; g = dh; break;
    case snowy_taiga_hills:             s = 0.300; d =  0.450; g = dh; break;
    case giant_tree_taiga:              s = 0.200; d =  0.200; g = dh; break;
    case giant_tree_taiga_hills:        s = 0.300; d =  0.450; g = dh; break;
    case wooded_mountains:              s = 0.500; d =  1.000; g = dh; break;
    case savanna:                       s = 0.050; d =  0.125; g = dh; break;
    case savanna_plateau:               s = 0.025; d =  1.500; g = dh; break;
    case badlands:                      s = 0.200; d =  0.100; g =  0; break;
    case wooded_badlands_plateau:       s = 0.025; d =  1.500; g =  0; break;
    case badlands_plateau:              s = 0.025; d =  1.500; g =  0; break;
    case warm_ocean:                    s = 0.100; d = -1.000; g =  0; break;
    case lukewarm_ocean:                s = 0.100; d = -1.000; g = dh; break;
    case cold_ocean:                    s = 0.100; d = -1.000; g = dh; break;
    case deep_warm_ocean:               s = 0.100; d = -1.800; g =  0; break;
    case deep_lukewarm_ocean:           s = 0.100; d = -1.800; g = dh; break;
    case deep_cold_ocean:               s = 0.100; d = -1.800; g = dh; break;
    case deep_frozen_ocean:             s = 0.100; d = -1.800; g = dh; break;
    case sunflower_plains:              s = 0.050; d =  0.125; g = dh; break;
    case desert_lakes:                  s = 0.250; d =  0.225; g =  0; break;
    case gravelly_mountains:            s = 0.500; d =  1.000; g = dh; break;
    case flower_forest:                 s = 0.400; d =  0.100; g = dh; break;
    case taiga_mountains:               s = 0.400; d =  0.300; g = dh; break;
    case swamp_hills:                   s = 0.300; d = -0.100; g = dh; break;
    case ice_spikes:                    s = 0.450; d =  0.425; g =  0; break;
    case modified_jungle:               s = 0.400; d =  0.200; g = dh; break;
    case modified_jungle_edge:          s = 0.400; d =  0.200; g = dh; break;
    case tall_birch_forest:             s = 0.400; d =  0.200; g = dh; break;
    case tall_birch_hills:              s = 0.500; d =  0.550; g = dh; break;
    case dark_forest_hills:             s = 0.400; d =  0.200; g = dh; break;
    case snowy_taiga_mountains:         s = 0.400; d =  0.300; g = dh; break;
    case giant_spruce_taiga:            s = 0.200; d =  0.200; g = dh; break;
    case giant_spruce_taiga_hills:      s = 0.200; d =  0.200; g = dh; break;
    case modified_gravelly_mountains:   s = 0.500; d =  1.000; g = dh; break;
    case shattered_savanna:             s = 1.225; d = 0.3625; g = dh; break;
    case shattered_savanna_plateau:     s = 1.212; d =  1.050; g = dh; break;
    case eroded_badlands:               s = 0.200; d =  0.100; g =  0; break;
    case modified_wooded_badlands_plateau: s = 0.300; d = 0.450; g = 0; break;
    case modified_badlands_plateau:     s = 0.300; d =  0.450; g =  0; break;
    case bamboo_jungle:                 s = 0.200; d =  0.100; g = dh; break;
    case bamboo_jungle_hills:           s = 0.300; d =  0.450; g = dh; break;
    default:
        return 0;
    }
    if (scale) *scale = s;
    if (depth) *depth = d;
    if (grass) *grass = g;
    return 1;
}


Range getVoronoiSrcRange(Range r)
{
    if (r.scale != 1)
    {
        printf("getVoronoiSrcRange() expects input range with scale 1:1\n");
        exit(1);
    }

    Range s; // output has scale 1:4
    int x = r.x - 2;
    int z = r.z - 2;
    s.scale = 4;
    s.x = x >> 2;
    s.z = z >> 2;
    s.sx = ((x + r.sx) >> 2) - s.x + 2;
    s.sz = ((z + r.sz) >> 2) - s.z + 2;
    if (r.sy < 1)
    {
        s.y = s.sy = 0;
    }
    else
    {
        int ty = r.y - 2;
        s.y = ty >> 2;
        s.sy = ((ty + r.sy) >> 2) - s.y + 2;
    }
    return s;
}


//==============================================================================
// Climate Bounds of Biomes (1.18+)
//==============================================================================

// A leaf of the parameter tree: its intervals and biome.
typedef struct { int32_t lo[6], hi[6]; int biome; } LeafBox;

static int collectLeaves(const BiomeTree *bt, int idx, int depth, int *out, int n)
{   // the same traversal as get_resulting_node()
    if (bt->steps[depth] == 0)
    {
        out[n++] = idx;
        return n;
    }
    uint32_t step;
    do
    {
        step = bt->steps[depth];
        depth++;
    }
    while (idx+step >= bt->len);
    uint32_t inner = bt->nodes[idx] >> 48;
    uint32_t i;
    for (i = 0; i < bt->order && inner < bt->len; i++, inner += step)
        n = collectLeaves(bt, inner, depth, out, n);
    return n;
}

static int64_t floorHalf(int64_t a)
{
    return a >= 0 ? a / 2 : -((-a + 1) / 2);
}

typedef struct { int64_t t; int32_t lo, hi; } BoundCand;

static int cmpBoundCandT(const void *a, const void *b)
{
    int64_t x = ((const BoundCand*)a)->t, y = ((const BoundCand*)b)->t;
    return x < y ? -1 : x > y;
}

static int cmpBoundCandLo(const void *a, const void *b)
{
    int32_t x = ((const BoundCand*)a)->lo, y = ((const BoundCand*)b)->lo;
    return x < y ? -1 : x > y;
}

// Does the union of the intervals c[0..n) cover all integers of [lo, hi]?
static int coversInterval(const BoundCand *c, int n, int32_t lo, int32_t hi, BoundCand *tmp)
{
    memcpy(tmp, c, n * sizeof(*c));
    qsort(tmp, n, sizeof(*tmp), cmpBoundCandLo);
    int64_t next = lo; // the first integer not covered yet
    int i;
    for (i = 0; i < n && next <= hi; i++)
    {
        if (tmp[i].lo > next)
            break; // a gap
        if (tmp[i].hi >= next)
            next = (int64_t) tmp[i].hi + 1;
    }
    return next > hi;
}

/* The smallest T such that leaf M loses to another leaf for every value v > T
 * of parameter k (with sign sgn, -1 mirrors the parameter), whatever the
 * other parameters are. A leaf L is strictly closer than M if its interval
 * contains M's in every other parameter but one (j), is closer in k, and the
 * leaves like L together cover M's interval in j: then the leaf covering the
 * value in j is at most as far in each other parameter and closer in k.
 * Returns INT64_MAX if there is no such T.
 */
static int64_t dominationThreshold(const LeafBox *leaves, int nl, const LeafBox *M,
    const uint8_t *contains, int k, int sgn, BoundCand *buf, BoundCand *tmp)
{
    int64_t mhi = sgn > 0 ? M->hi[k] : -(int64_t)M->lo[k];
    int64_t best = INT64_MAX;
    int j, l;
    for (j = 0; j < 6; j++)
    {
        if (j == k)
            continue;
        int n = 0;
        for (l = 0; l < nl; l++)
        {
            const LeafBox *L = &leaves[l];
            if ((contains[l] | (1 << k) | (1 << j)) != 0x3F)
                continue;
            int64_t llo = sgn > 0 ? L->lo[k] : -(int64_t)L->hi[k];
            int64_t lhi = sgn > 0 ? L->hi[k] : -(int64_t)L->lo[k];
            if (lhi <= mhi)
                continue; // not closer for large v
            // for v > mhi: |v - M| = v - mhi, |v - L| < it when 2v > llo + mhi
            int64_t t = floorHalf(llo + mhi);
            buf[n].t = t > mhi ? t : mhi;
            buf[n].lo = L->lo[j];
            buf[n].hi = L->hi[j];
            n++;
        }
        // the candidates by threshold: the more of them, the more they
        // cover, so the shortest covering prefix is found by bisection
        qsort(buf, n, sizeof(*buf), cmpBoundCandT);
        if (n == 0 || !coversInterval(buf, n, M->lo[j], M->hi[j], tmp))
            continue;
        int a = 0, z = n - 1; // the prefix up to z covers
        while (a < z)
        {
            int mid = (a + z) / 2;
            if (coversInterval(buf, mid + 1, M->lo[j], M->hi[j], tmp))
                z = mid;
            else
                a = mid + 1;
        }
        if (buf[z].t < best)
            best = buf[z].t;
    }
    return best;
}

int getClimateBoundParas(const BiomeClimateBounds *b, int paras[NP_MAX])
{
    static const int order[] = {
        NP_TEMPERATURE, NP_HUMIDITY, NP_WEIRDNESS, NP_EROSION, NP_CONTINENTALNESS,
    };
    int i, n = 0;
    for (i = 0; i < (int) (sizeof(order) / sizeof(order[0])); i++)
    {
        int p = order[i];
        if (b->lo[p] > -6000 || b->hi[p] < 6000)
            paras[n++] = p;
    }
    return n;
}

int climateMayBeWithin(const BiomeNoise *bn, const BiomeClimateBounds *b,
    const int *paras, int npara, int x, int z, uint32_t sample_flags)
{
    double px, pz;
    int i;
    getBiomeNoisePos(bn, x, z, sample_flags, &px, &pz);
    for (i = 0; i < npara; i++)
    {
        int64_t v = sampleBiomeNoisePara(bn, paras[i], px, pz);
        if (v < b->lo[paras[i]] || v > b->hi[paras[i]])
            return 0;
    }
    return 1;
}

int getBiomeClimateBounds(BiomeClimateBounds *b, int mc, const uint64_t biomes[4])
{
    int i, k;
    for (i = 0; i < NP_MAX; i++)
    {
        b->lo[i] = INT32_MIN;
        b->hi[i] = INT32_MAX;
    }
    if (mc < MC_1_18)
        return 0;
    // 26.4 measures the parameter ranges half-open (see gameTreeBiome()):
    // the derivation below assumes closed ranges, so there are no bounds yet
    if (mc >= MC_26_4)
        return 0;
    // Sulfur Caves can replace the biome of any leaf (see climateToBiome())
    if (mc >= MC_26_2 && (biomes[sulfur_caves >> 6] >> (sulfur_caves & 63) & 1))
        return 0;

    const BiomeTree *bt = getBiomeTree(mc);
    int *idx = (int*) malloc(bt->len * sizeof(int));
    LeafBox *leaves = (LeafBox*) malloc(bt->len * sizeof(LeafBox));
    uint8_t *contains = (uint8_t*) malloc(bt->len);
    BoundCand *buf = (BoundCand*) malloc(bt->len * sizeof(BoundCand));
    BoundCand *tmp = (BoundCand*) malloc(bt->len * sizeof(BoundCand));
    int nl = collectLeaves(bt, 0, 0, idx, 0);
    for (i = 0; i < nl; i++)
    {
        uint64_t node = bt->nodes[idx[i]];
        for (k = 0; k < 6; k++)
        {
            int p = (node >> 8*k) & 0xFF;
            leaves[i].lo[k] = bt->param[2*p + 0];
            leaves[i].hi[k] = bt->param[2*p + 1];
        }
        leaves[i].biome = getLeafBiome(mc, bt, idx[i]);
    }

    // the largest threshold over the leaves of the biomes, for each parameter
    // and direction (the depth is not used: it depends on three noises)
    int64_t thr[6][2];
    for (k = 0; k < 6; k++)
        thr[k][0] = thr[k][1] = INT64_MIN;
    int found = 0;
    for (i = 0; i < nl; i++)
    {
        const LeafBox *M = &leaves[i];
        if (!(biomes[M->biome >> 6] >> (M->biome & 63) & 1))
            continue;
        found = 1;
        int l;
        for (l = 0; l < nl; l++)
        {
            contains[l] = 0;
            for (k = 0; k < 6; k++)
                if (leaves[l].lo[k] <= M->lo[k] && leaves[l].hi[k] >= M->hi[k])
                    contains[l] |= 1 << k;
        }
        for (k = 0; k < 6; k++)
        {
            if (k == NP_DEPTH)
                continue;
            int d;
            for (d = 0; d < 2; d++)
            {
                if (thr[k][d] == INT64_MAX)
                    continue;
                int64_t t = dominationThreshold(leaves, nl, M, contains, k, d ? -1 : +1, buf, tmp);
                if (t > thr[k][d])
                    thr[k][d] = t;
            }
        }
    }
    for (k = 0; k < 6; k++)
    {
        if (k == NP_DEPTH)
            continue;
        if (!found)
        {   // none of the biomes generates: reject every value
            b->lo[k] = 1;
            b->hi[k] = 0;
            continue;
        }
        if (thr[k][0] < INT32_MAX)
            b->hi[k] = (int32_t) thr[k][0];
        if (thr[k][1] < INT32_MAX)
            b->lo[k] = (int32_t) -thr[k][1];
    }
    free(idx);
    free(leaves);
    free(contains);
    free(buf);
    free(tmp);
    return 1;
}

// Whether the leaves @list (indices into @leaves) cover every point of the
// climate box [-10000, 10000] in the parameters from @k on (all but the
// depth). The box is cut at every bound of the leaves; a leaf (closed
// intervals) that holds the middle of a cell holds the whole cell, and the
// cells with their borders make up the box.
static int coversBox(const LeafBox *leaves, const int *list, int n, int k)
{
    if (k == NP_DEPTH)
        k++;
    if (k >= 6)
        return n > 0;
    if (n == 0)
        return 0;
    const int32_t B = 10000;
    int32_t *cuts = (int32_t*) malloc((2 * n + 2) * sizeof(int32_t));
    int *sub = (int*) malloc(n * sizeof(int));
    int nc = 0, i, j, ok = 1;
    cuts[nc++] = -B;
    cuts[nc++] = B;
    for (i = 0; i < n; i++)
    {
        const LeafBox *L = &leaves[list[i]];
        if (L->lo[k] > -B && L->lo[k] < B)
            cuts[nc++] = L->lo[k];
        if (L->hi[k] > -B && L->hi[k] < B)
            cuts[nc++] = L->hi[k];
    }
    for (i = 1; i < nc; i++)    // insertion sort, few values
    {
        int32_t v = cuts[i];
        for (j = i; j > 0 && cuts[j-1] > v; j--)
            cuts[j] = cuts[j-1];
        cuts[j] = v;
    }
    for (i = 0; i + 1 < nc && ok; i++)
    {
        if (cuts[i] == cuts[i+1])
            continue;
        // twice the middle of the cell, compared with twice the bounds
        const int64_t m2 = (int64_t) cuts[i] + cuts[i+1];
        int ns = 0;
        for (j = 0; j < n; j++)
        {
            const LeafBox *L = &leaves[list[j]];
            if (2 * (int64_t) L->lo[k] <= m2 && m2 <= 2 * (int64_t) L->hi[k])
                sub[ns++] = list[j];
        }
        ok = coversBox(leaves, sub, ns, k + 1);
    }
    free(cuts);
    free(sub);
    return ok;
}

int getBiomeDepthFloor(int mc, const uint64_t biomes[4], int64_t *floorOut)
{
    if (mc < MC_1_18)
        return 0;
    // 26.4 measures the parameter ranges half-open (see gameTreeBiome()):
    // the derivation below assumes closed ranges, so there are no bounds yet
    if (mc >= MC_26_4)
        return 0;
    // Sulfur Caves can replace the biome of any leaf (see climateToBiome())
    if (mc >= MC_26_2 && (biomes[sulfur_caves >> 6] >> (sulfur_caves & 63) & 1))
        return 0;
    const BiomeTree *bt = getBiomeTree(mc);
    int *idx = (int*) malloc(bt->len * sizeof(int));
    LeafBox *leaves = (LeafBox*) malloc(bt->len * sizeof(LeafBox));
    int *list = (int*) malloc(bt->len * sizeof(int));
    char *inSet = (char*) malloc(bt->len);
    int nl = collectLeaves(bt, 0, 0, idx, 0);
    int i, k, found = 0, ok = 1;
    for (i = 0; i < nl; i++)
    {
        uint64_t node = bt->nodes[idx[i]];
        for (k = 0; k < 6; k++)
        {
            int p = (node >> 8*k) & 0xFF;
            leaves[i].lo[k] = bt->param[2*p + 0];
            leaves[i].hi[k] = bt->param[2*p + 1];
        }
        leaves[i].biome = getLeafBiome(mc, bt, idx[i]);
        inSet[i] = (biomes[leaves[i].biome >> 6] >> (leaves[i].biome & 63)) & 1;
    }
    int64_t best = INT64_MAX;
    for (i = 0; i < nl && ok; i++)
    {
        if (!inSet[i])
            continue;
        found = 1;
        const LeafBox *M = &leaves[i];
        // a single depth, every other range inside the box
        if (M->lo[NP_DEPTH] != M->hi[NP_DEPTH])
            ok = 0;
        for (k = 0; k < 6 && ok; k++)
            if (k != NP_DEPTH && (M->lo[k] < -10000 || M->hi[k] > 10000))
                ok = 0;
        if (!ok)
            break;
        const int32_t dM = M->lo[NP_DEPTH];
        // the highest single depth below dM whose leaves (of other biomes)
        // cover the box
        int32_t s = INT32_MIN;
        int covered = 0;
        for (;;)
        {
            int32_t next = INT32_MIN;
            int l;
            for (l = 0; l < nl; l++)
            {
                const LeafBox *L = &leaves[l];
                if (!inSet[l] && L->lo[NP_DEPTH] == L->hi[NP_DEPTH] && L->lo[NP_DEPTH] < dM &&
                    L->lo[NP_DEPTH] > next && (s == INT32_MIN || L->lo[NP_DEPTH] < s))
                    next = L->lo[NP_DEPTH];
            }
            if (next == INT32_MIN)
                break;
            s = next;
            int n = 0;
            for (l = 0; l < nl; l++)
            {
                const LeafBox *L = &leaves[l];
                if (!inSet[l] && L->lo[NP_DEPTH] == s && L->hi[NP_DEPTH] == s)
                    list[n++] = l;
            }
            if (coversBox(leaves, list, n, 0))
            {
                covered = 1;
                break;
            }
        }
        if (!covered)
        {
            ok = 0;
            break;
        }
        // below the middle the covering leaf at s is nearer
        int64_t f = ((int64_t) dM + s) >> 1;
        if (f < best)
            best = f;
    }
    free(idx);
    free(leaves);
    free(list);
    free(inSet);
    if (!ok || !found)
        return 0;
    *floorOut = best;
    return 1;
}
