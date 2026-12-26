#!/usr/bin/python3 -I
"""A wet apple, traced live by the graphics card. Drag to turn it, U switches the upscaling (FSR, and DLSS on RTX cards), Escape closes.
   nival-apple            as fast as the card can; the title shows the FPS
   nival-apple --test     how fast is this card: 8 seconds at 1920x1080 without any limit, half of it with upscaling
   nival-apple --shot F   save one picture (PPM) without opening a window"""
import ctypes as C, math, os, subprocess, sys, time

ME = os.path.realpath(__file__)
STEAM = "com.valvesoftware.Steam"

def best_card():
    """NVIDIA's driver only exists inside Flatpak apps on Nival, so the test runs in Steam's box there."""
    if os.path.exists("/.flatpak-info") or os.environ.get("NIVAL_APPLE_HERE"): return
    try: pick = subprocess.run(["/usr/lib/nival/bin/game", "--gpu"], capture_output=True, text=True, timeout=5).stdout.strip()
    except (OSError, subprocess.TimeoutExpired): return
    if pick.startswith("pci-"): os.environ.setdefault("DRI_PRIME", pick)
    if not pick.startswith("NVIDIA"): return
    if subprocess.run(["flatpak", "info", STEAM], capture_output=True).returncode: return
    fast = os.path.expanduser("~/.local/share/nival-apple")      # the version with NVIDIA DLSS, when it is on this PC
    if "--shot" not in sys.argv and os.path.exists(fast + "/apple-dlss"):
        if subprocess.run(["flatpak", "run", "--command=" + fast + "/apple-dlss", "--filesystem=%s:ro" % fast, "--env=MANGOHUD=0", STEAM, *sys.argv[1:]]).returncode == 0: sys.exit(0)
    args = [os.path.abspath(a) if i and sys.argv[i] == "--shot" else a for i, a in enumerate(sys.argv[1:])]
    share = ["--filesystem=" + os.path.dirname(a) for a in args if a.startswith("/")]
    os.execvp("flatpak", ["flatpak", "run", "--command=python3", "--filesystem=%s:ro" % ME, *share, "--env=MANGOHUD=0",
              "--env=__NV_PRIME_RENDER_OFFLOAD=1", "--env=__GLX_VENDOR_LIBRARY_NAME=nvidia", "--env=__GL_SYNC_TO_VBLANK=0", STEAM, "-I", ME, *args])

VERTEX = "#version 130\nin vec2 a; void main() { gl_Position = vec4(a, 0., 1.); }"
FRAGMENT = r"""#version 130
uniform vec2 size; uniform float time, turn, pass; out vec4 color;

const float FLOOR = -.865;
const vec3 KEY = vec3(-.725, .580, .372), RIM = vec3(.86, .30, -.41), TOP = vec3(.10, .93, -.35);

float h1(vec3 p) { p = fract(p * .1031); p += dot(p, p.zyx + 31.32); return fract((p.x + p.y) * p.z); }
vec3 h3(vec3 p) { p = fract(p * vec3(.1031, .1030, .0973)); p += dot(p, p.yxz + 33.33); return fract((p.xxy + p.yxx) * p.zyx); }
vec3 seed; vec3 rnd() { seed += vec3(17.13, 31.7, 47.9); return h3(seed); }           /* new dice for every use, pixel and frame */
vec3 ball() { vec3 r = rnd(); float a = r.x * 6.28318, z = r.y * 2. - 1.; return vec3(sqrt(1. - z * z) * vec2(cos(a), sin(a)), z); }
/* Fresnel's equations: how much a clear surface mirrors at this angle, both polarisations; n = refractive index */
float fresnel(float c, float n) { c = clamp(c, 0., 1.); float g = sqrt(n * n - 1. + c * c), a = (g - c) / (g + c), b = (c * (g + c) - 1.) / (c * (g - c) + 1.); return .5 * a * a * (1. + b * b); }
/* GGX: the tilt of the tiny facets that make a surface dull; a = roughness squared */
vec3 facet(vec3 n, float a) { vec3 r = rnd(); float t2 = a * a * r.x / max(1. - r.x, 1e-4), c = inversesqrt(1. + t2), s = sqrt(max(0., 1. - c * c)), f = 6.28318 * r.y;
    vec3 u = normalize(cross(n, abs(n.y) < .9 ? vec3(0,1,0) : vec3(1,0,0))); return u * (s * cos(f)) + cross(n, u) * (s * sin(f)) + n * c; }
/* light bleeding through flesh: each colour dies off with its own depth, red goes furthest (Beer-Lambert) */
vec3 bleed(float c) { vec3 w = vec3(.42, .085, .045); return max(vec3(c), 0.) * .82 + .18 * exp(-max(vec3(-c), 0.) / w) * smoothstep(-1., .35, c) * vec3(.62, .30, .25); }
float noise(vec3 p) {
    vec3 i = floor(p), f = fract(p); f = f * f * (3. - 2. * f);
    return mix(mix(mix(h1(i), h1(i + vec3(1,0,0)), f.x), mix(h1(i + vec3(0,1,0)), h1(i + vec3(1,1,0)), f.x), f.y),
               mix(mix(h1(i + vec3(0,0,1)), h1(i + vec3(1,0,1)), f.x), mix(h1(i + vec3(0,1,1)), h1(i + vec3(1,1,1)), f.x), f.y), f.z);
}
float fbm(vec3 p) { return .5 * noise(p) + .27 * noise(p * 2.03 + 7.) + .15 * noise(p * 4.1 + 3.) + .08 * noise(p * 8.3); }

/* ---- shape: everything about the apple is in its own, turned space */
vec3 own(vec3 p) {
    float c = cos(.13), s = sin(.13); p.xy = vec2(c * p.x + s * p.y, -s * p.x + c * p.y);
    c = cos(turn), s = sin(turn); p.xz = vec2(c * p.x - s * p.z, s * p.x + c * p.z); return p;
}
vec3 world(vec3 p) {
    float c = cos(turn), s = sin(turn); p.xz = vec2(c * p.x + s * p.z, -s * p.x + c * p.z);
    c = cos(.13), s = sin(.13); p.xy = vec2(c * p.x - s * p.y, s * p.x + c * p.y); return p;
}
float body(vec3 p) {
    p.x += .035 * p.y; float r = sqrt(dot(p.xz, p.xz) + .0016), an = atan(p.z, p.x), y = p.y;
    r *= 1.060 - .165 * y + .060 * y * y;
    r += .020 * cos(5. * an + .4) * smoothstep(.0, -.75, y) + .016 * cos(2. * an + 1.) + .013 * cos(3. * an + 2.) * smoothstep(-.3, .6, y);
    y = y * .665 + .022 * cos(an + .6) * r + .010 * cos(5. * an) * smoothstep(.7, .2, r) * step(0., y);
    return (length(vec2(r - .385, y)) - .565) * .64;
}
float stem(vec3 p) {
    float y = clamp(p.y, .42, 1.02), k = (y - .42) / .60;
    vec3 c = vec3(.15 * k * k, y, .07 * k * k * k);
    return (length(p - c) - mix(.015, .019, k) - .013 * smoothstep(.84, 1., k) - .005 * noise(vec3(p.xz * 60., p.y * 12.))) * .7;
}
vec2 map(vec3 p) { float a = body(p), b = stem(p); return a < b ? vec2(a, 0.) : vec2(b, 1.); }

/* ---- water: height of the drops above the skin */
float layer(vec3 p, float n, float keep, float seed) {
    vec3 q = p * n, i = floor(q - .5); float h = 0.;
    for (int k = 0; k < 8; k++) {
        vec3 c = i + vec3(k & 1, (k >> 1) & 1, k >> 2), r = h3(c + seed);
        if (h1(c + seed + 9.) > keep) continue;
        vec3 d = q - (c + .5 + (r - .5) * .36); d.y *= d.y > 0. ? .82 : 1.06;      /* hanging a little */
        float R = .16 + .25 * r.x * r.y; h = max(h, R * R - dot(d, d));
    }
    return .70 * sqrt(h) / n;
}
float runners(vec3 p) {                         /* a few heavy drops slide down */
    float an = atan(p.z, p.x) / 6.28318 * 11. + .5, id = floor(an); vec3 r = h3(vec3(id, 4., 7.));
    float r0 = length(p.xz), s = fract(time * (.012 + .02 * r.x) + r.y), y0 = .60 - 1.30 * s * s;
    float x = (fract(an) - .5 - .22 * (r.z - .5) - .03 * sin(p.y * 9. + r.x * 6.)) / 11. * 6.28318 * r0, y = p.y - y0, R = .040 + .022 * r.z;
    return .62 * sqrt(max(0., R * R - x * x - y * y * (y > 0. ? .34 : 1.05))) * smoothstep(.12, .35, r0) * step(.45, r.x + r.y);
}
float water(vec3 p) {
    float a = noise(p * 13.), b = noise(p * 13. + 30.); vec3 u = p + .020 * (vec3(a, b, 1. - .5 * (a + b)) - .5);
    float some = smoothstep(.30, .58, noise(p * 2.3 + 11.));
    return max(max(layer(u, 5.6, .42, 1.), layer(u, 10.5, .40 + .35 * some, 40.)), max(max(layer(u, 21., .42 + .40 * some, 90.), layer(p, 46., .30 + .45 * some, 150.)), runners(u))); }

vec3 grad(vec3 p) { vec2 e = vec2(.0012, -.0012);
    return normalize(e.xyy * map(p + e.xyy).x + e.yyx * map(p + e.yyx).x + e.yxy * map(p + e.yxy).x + e.xxx * map(p + e.xxx).x); }

/* ---- the studio around it */
float box(vec2 p, vec2 b, float soft) { vec2 d = abs(p) - b; return smoothstep(soft, -soft, length(max(d, 0.)) + min(max(d.x, d.y), 0.)); }
float lamp(vec3 d, vec3 at, vec2 half_, float soft) {
    float f = dot(d, at); if (f <= 0.) return 0.; vec3 u = normalize(cross(at, vec3(0,1,0))), v = cross(u, at);
    vec2 q = vec2(dot(d, u), dot(d, v)) / f; return box(q, half_, soft) * (1. - .35 * dot(q / half_, q / half_) * .5);
}
float window(vec3 d) {                                                               /* tall window: 2 x 3 panes, a little uneven like old glass */
    float f = dot(d, KEY); if (f <= 0.) return 0.; vec3 u = normalize(cross(KEY, vec3(0,1,0))), v = cross(u, KEY); vec2 q = vec2(dot(d, u), dot(d, v)) / f, b = vec2(.19, .47);
    float bars = smoothstep(.016, .026, abs(q.x)) * smoothstep(.016, .026, abs(abs(q.y) - b.y / 3.)); return box(q, b, .012) * bars * (.80 + .45 * (q.y / b.y * .5 + .5));
}
vec3 studio(vec3 d) {                                                                /* a dark room: window, strip light behind, dim ceiling */
    return vec3(1., .975, .94) * 13. * window(d) + vec3(.80, .90, 1.) * 8.5 * lamp(d, normalize(RIM), vec2(.075, .72), .03)
         + vec3(1., .96, .9) * .16 * lamp(d, normalize(TOP), vec2(.8, .40), .30) + vec3(.0028, .0032, .0042) * (.6 + .8 * max(d.y, 0.));
}
vec3 behind(vec3 d) { return vec3(0.); }
/* the pale dots every apple has: laid out on the skin itself, small and dense below, larger and sparse on the shoulders */
float dots(vec3 p, float n, float keep, float big, float s0) {
    float r = length(p.xz), th = atan(p.y * .85, r) * n, row = floor(th), best = 0.;
    for (int k = -1; k < 2; k++) {
        float w = row + float(k), cols = max(3., floor(6.28318 * cos(clamp((w + .5) / n, -1.55, 1.55)) * n)), x = (atan(p.z, p.x) / 6.28318 + .5) * cols, c = floor(x);
        for (int m = -1; m < 2; m++) { vec3 h = h3(vec3(mod(c + float(m), cols), w, s0)); if (h.z > keep) continue;
            vec2 e = vec2(x - c - float(m) - .2 - .6 * h.x, th - w - .2 - .6 * h.y); float R = big * (.45 + .75 * h.x * h.y + .25 * h.z / keep); e.x *= .8 + .4 * h.y;
            best = max(best, smoothstep(R, R * .55, length(e) + .05 * (noise(p * 160.) - .5)) * (.55 + .45 * h.y)); }
    }
    return best;
}
vec3 skin(vec3 p) {
    float an = atan(p.z, p.x), r = length(p.xz); vec2 dir = vec2(cos(an), sin(an)); float up = p.y;
    float wob = .16 * noise(p * 5.) + .05 * noise(p * 17.);
    float broad = fbm(vec3(dir * 4.5 + wob, up * 1.1)), thin = fbm(vec3(dir * 21. + wob * 4., up * 2.6 + 5.)), hair = fbm(vec3(dir * 70. + wob * 9., up * 6.));
    float mott = fbm(p * 11.), fine = noise(p * 75.);
    float sunny = smoothstep(-2.0, -.30, dot(dir, vec2(.8, .6)) + 1.1 * (fbm(p * 1.5 + 3.) - .5) + .30 * up);
    vec3 ground = mix(vec3(.40, .215, .075), vec3(.33, .25, .085), smoothstep(.35, .70, noise(p * 2.6) + .25 * up)) * (.82 + .34 * mott);
    float streak = clamp(.75 * thin + .45 * broad + .50 * hair - .42, 0., 1.);
    vec3 red = mix(vec3(.310, .020, .016), vec3(.085, .0040, .008), smoothstep(.02, .85, streak + .25 * sunny - .08)) * (.74 + .55 * mott);
    red = mix(red, vec3(.34, .060, .024), .38 * smoothstep(.56, .30, broad + .25 * (hair - .5)) * (1. - .6 * sunny));        /* thinner red: the yellow shines through */
    float cover = smoothstep(-.12, .62, sunny * .92 + .70 * (broad - .5) + .52 * (thin - .5) + .34 * (hair - .5));
    cover *= smoothstep(.10, .52, r + .60 * (thin - .5) + .25 * (hair - .5) + step(up, 0.) * .15);
    vec3 c = mix(ground, red, cover * .96) * (.93 + .14 * fine);
    float d = max(dots(p, 15., .62, .085, 3.) * .85, dots(p, 27., .50 - .30 * up, .10, 8.) * .75);
    c = mix(c, mix(vec3(.50, .33, .17), c, .18), d * (.35 + .65 * cover));
    float rust = smoothstep(.34, .07, r + .24 * (thin - .5) + .10 * (fine - .5)) * step(0., up);
    c = mix(c, vec3(.20, .130, .055) * (.55 + .8 * mott), rust * .85);
    return mix(c, vec3(.05, .035, .02), smoothstep(.12, .03, r) * step(up, 0.));
}

/* ---- tracing */
float march(vec3 o, vec3 d, int steps) {
    float b = dot(o, d), k = b * b - dot(o, o) + 1.42; if (k < 0.) return -1.;       /* outside its ball: nothing to do */
    float t = max(0., -b - sqrt(k)), far = -b + sqrt(k);
    for (int i = 0; i < steps; i++) { float h = map(o + d * t).x; if (h < .0006 * (1. + t * .3)) return t; t += h * 1.12; if (t > far) break; }
    return -1.;
}
float shade(vec3 o, vec3 d) {                                                        /* soft shadow */
    float s = 1., t = .03; for (int i = 0; i < 14; i++) { float h = body(o + d * t); s = min(s, 7. * h / t); t += clamp(h * 1.3, .04, .24); if (s < .01 || t > 2.2) break; }
    return clamp(s, 0., 1.);
}
vec3 lit(vec3 p, vec3 gn, float under, out float sun, out float ao, out vec3 L) {        /* light arriving at the skin, sampled */
    L = normalize(own(normalize(KEY + .22 * ball()))); vec3 R = normalize(own(normalize(normalize(RIM) + .20 * ball()))), T = normalize(own(normalize(normalize(TOP) + .5 * ball())));
    vec3 h = normalize(gn + .98 * ball()); ao = 1.; float t = .03; for (int i = 0; i < 3; i++) { ao = min(ao, map(p + h * t).x / t * 2.2); t *= 2.6; } ao = clamp(ao, 0., 1.);
    float a = dot(gn, L), b = dot(gn, R), c = dot(gn, T); vec3 o = p + gn * .012; sun = a > 0. ? shade(o, L) : 0.;
    float soft = a > 0. ? sun : 1.; vec3 sum = vec3(1., .975, .94) * 1.50 * bleed(a) * soft * under + vec3(.0085, .0085, .0100) * ao + vec3(.022, .012, .007) * ao * max(0., -world(gn).y);
    if (rnd().x < .6) sum += vec3(.80, .90, 1.) * (.80 / .6) * bleed(b) * (b > 0. ? shade(o + gn * .02, R) : 1.);
    else if (c > 0.) sum += vec3(.10 / .4) * c * shade(o, T);
    return sum;
}
vec3 mirror(vec3 p, vec3 gn, vec3 q) { return march(p + gn * .02, q, 14) > 0. ? vec3(.02, .001, .001) : studio(world(q)); }
vec3 apple(vec3 p, vec3 rd, bool rich) {                                             /* p and rd in the apple's own space */
    vec3 gn = grad(p), L; float sun, ao; bool wood = map(p).y > .5;
    if (wood) {
        float g = noise(vec3(p.xz * 90., p.y * 14.)); vec3 c = mix(vec3(.050, .026, .013), vec3(.20, .12, .058), g * .7 + .5 * smoothstep(.75, .93, p.y));
        vec3 n = normalize(gn + .35 * (vec3(noise(p * vec3(120., 16., 120.)), 0., noise(p * vec3(120., 16., 120.) + 9.)) - .25));
        return c * lit(p, n, 1., sun, ao, L) + .02 * studio(world(reflect(rd, normalize(n + .25 * ball()))));
    }
    vec3 fine = vec3(noise(p * 46.), noise(p * 46. + 40.), noise(p * 46. + 80.)) - .5, n = normalize(gn + .007 * fine + .016 * (vec3(noise(p * 6.5), noise(p * 6.5 + 40.), noise(p * 6.5 + 80.)) - .5));
    if (rich) {
        /* the drops are really there: walk the ray through the thin layer above the skin until it meets water */
        float slope = max(-dot(rd, gn), .12), top = .058, back = min(top / slope, .30), hit = -1.; vec3 a = p - rd * back; float st = back / 9., at = st * rnd().x, w = 0., before = 0.;
        for (int i = 0; i < 10; i++) { vec3 x = a + rd * at; float e = body(x) / .80; vec3 foot = x - gn * e; w = water(foot);
            if (e < w && w > .0008) { float lo = at - st, hi = at; for (int k = 0; k < 4; k++) { float m = .5 * (lo + hi); x = a + rd * m; e = body(x) / .80; if (e < water(x - gn * e)) hi = m; else lo = m; } hit = hi; break; }
            at += st; if (at > back) break; }
        if (hit > 0.) {
            vec3 x = a + rd * hit; float e = body(x) / .80; vec3 foot = x - gn * e, g0 = gn; w = water(foot); float d = .0014;
            vec3 u = normalize(cross(g0, vec3(.31, .9, .2))), v = cross(g0, u);
            vec2 g = vec2(water(foot + u * d) - water(foot - u * d), water(foot + v * d) - water(foot - v * d)) / (2. * d); float m = length(g); g *= min(1., 2.2 / max(m, .001));
            vec3 wn = normalize(g0 - u * g.x - v * g.y); if (dot(wn, rd) > -.02) wn = normalize(wn - rd * (dot(wn, rd) + .02));
            vec3 t = refract(rd, wn, 1. / 1.333); float in_ = max(e, .0) / max(-dot(t, g0), .25); vec3 floor_ = x + t * in_;
            vec3 light = lit(floor_, g0, 1., sun, ao, L);
            /* a drop is a lens: the light bends in through its surface and gathers on the far side */
            vec3 toL = L - g0 * dot(L, g0); float side = dot(normalize(wn - g0 * dot(wn, g0) + 1e-4), normalize(toL + 1e-4)), edge = smoothstep(.03, .55, 1. - dot(wn, g0));
            light *= clamp(.82 - 2.3 * side * edge, .16, 4.2) * mix(1., .55, smoothstep(.70, 1., edge));
            vec3 c = skin(floor_) * light * vec3(.98, .99, 1.);
            float f = fresnel(dot(-rd, wn), 1.333); vec3 q = reflect(rd, wn); if (dot(q, g0) < 0.) q = reflect(q, g0);
            vec3 inner = reflect(t, normalize(mix(g0, -wn, .75)));                   /* the bright spot opposite the lamp */
            return c * (1. - f) + mirror(foot, g0, q) * f * 1.35 + skin(floor_) * studio(world(inner)) * .10;
        }
    }
    float shadow = 1.; vec3 K = own(KEY), kt = K - gn * dot(K, gn); if (rich) { float hgt = max(water(p + kt * .012), water(p + kt * .026) - .010); shadow = 1. - .80 * smoothstep(.001, .012, hgt); }
    vec3 light = lit(p, n, shadow, sun, ao, L); vec3 alb = skin(p); vec3 c = alb * light;
    float film = rich ? smoothstep(.46, .62, fbm(p * 3.1 + 20.)) : .3;
    c *= mix(vec3(1.), vec3(.86, .74, .74), film); float                             /* wet things are darker: light is trapped under the water */ rough = mix(.0075 + .010 * noise(p * 9. + 4.), .0020, film);                              /* waxy skin; thin film of water */
    vec3 m = facet(n, rough), q = reflect(rd, m); if (dot(q, gn) < 0.) q = reflect(q, gn);
    float f = fresnel(dot(-rd, m), mix(1.46, 1.333, film));
    return c + mirror(p, gn, q) * f * mix(ao, 1., .5) * mix(.6, 1., shadow);
}
vec3 scene(vec3 o, vec3 d) {
    vec3 oo = own(o), od = own(d); float t = march(oo, od, 110), tf = d.y < 0. ? (FLOOR - o.y) / d.y : -1.;
    if (t > 0. && (tf < 0. || t < tf)) return apple(oo + od * t, od, true);
    if (tf < 0. || tf > 14.) return vec3(0.);
    vec3 p = o + d * tf; vec2 q = p.xz; vec3 dp = vec3(q.x, 0., q.y), n = vec3(0,1,0); float far = length(q);     /* an old dark table, wet in places */
    vec2 g2 = mat2(.966, -.259, .259, .966) * q; float plank = floor(g2.y / .92 + .37), py = fract(g2.y / .92 + .37); vec3 pr = h3(vec3(plank, 3., 8.));
    vec3 gp = vec3(g2.x * .75 + pr.x * 30., g2.y * 9. + pr.y * 20. + 1.4 * noise(vec3(g2.x * 1.1 + pr.z * 9., g2.y * 2., 2.)), pr.z * 9.);
    float grain = fbm(gp), fib = noise(vec3(g2.x * 7., g2.y * 130., pr.x * 9.)), gap = smoothstep(.012, .004, min(py, 1. - py)), wet = smoothstep(.44, .60, fbm(dp * 1.5 + 6.) + .10 * smoothstep(1.9, .8, far));
    vec3 wood = mix(vec3(.105, .056, .030), vec3(.030, .015, .009), smoothstep(.25, .72, grain + .22 * (fib - .5))) * (.75 + .5 * pr.y) * mix(1., .50, wet) * (1. - .9 * gap);
    float near = smoothstep(3.2, .8, far), e = .003, b0 = max(layer(dp, 5., .42 * near, 200.), layer(dp, 13., .45 * near, 260.)), drop = 0.;
    if (b0 > .0012) { vec2 g = (vec2(max(layer(dp + vec3(e,0,0), 5., .42 * near, 200.), layer(dp + vec3(e,0,0), 13., .45 * near, 260.)), max(layer(dp + vec3(0,0,e), 5., .42 * near, 200.), layer(dp + vec3(0,0,e), 13., .45 * near, 260.))) - b0) / e;
        g *= min(1., 1.6 / max(length(g), .001)); n = normalize(vec3(-g.x, 1., -g.y)); drop = 1.; }
    else n = normalize(vec3((fib - .5) * .10, 1., (grain - .5) * .16 + (fib - .5) * .14) * vec3(1. - .93 * wet, 1., 1. - .93 * wet));
    float rough = drop > 0. ? .002 : mix(.16, .012, wet);
    vec3 r = reflect(d, facet(n, rough)); r.y = abs(r.y); float f = fresnel(dot(-d, n), mix(1.45, 1.333, max(drop, wet)));
    /* light on the wood: the window, blocked by the apple, and the red glow the apple throws back */
    vec3 ro = own(p + vec3(0., .004, 0.)), L = normalize(KEY + .20 * ball()), lo = own(L); float sun = shade(ro, lo); vec3 up = normalize(vec3(0,1,0) + .98 * ball()); float tb = march(ro, own(up), 16);
    float pool = smoothstep(3.3, .5, length(q - vec2(-.25, .15))); vec3 light = vec3(1., .975, .94) * 1.05 * L.y * sun * pool + (tb > 0. ? vec3(.050, .006, .004) : vec3(.008, .008, .009)) * pool;
    if (drop > 0.) light *= clamp(.8 - 1.5 * dot(n.xz, KEY.xz), .3, 2.5);
    vec3 rd = own(r); float tr = march(ro, rd, 48);
    vec3 c = wood * light * (1. - f) + (tr > 0. ? apple(ro + rd * tr, rd, false) : studio(r) * mix(.8, 1., drop)) * f * mix(.45, 1., max(wet, drop)) * mix(pool, 1., .25);
    return c * smoothstep(7., 2., far);
}
void main() {
    seed = vec3(gl_FragCoord.xy, mod(pass * 7.31, 911.)); vec3 j = rnd();
    vec2 q = (2. * (gl_FragCoord.xy + j.xy - .5) - size) / min(size.y, size.x * .85);
    vec3 o = vec3(.25, 1.30, 5.6), a = vec3(0., -.010, 0.), f = normalize(a - o), r = normalize(cross(f, vec3(0,1,0))), u = cross(r, f);
    vec3 d = normalize(f * 4.9 + r * q.x + u * q.y); j = rnd();                        /* a lens: sharp at the front of the apple only */
    vec3 focus = o + d * (4.95 / dot(d, f)); float an = j.x * 6.28318; o += (r * cos(an) + u * sin(an)) * sqrt(j.y) * .026; d = normalize(focus - o);
    vec3 c = min(scene(o, d), vec3(14.));
    c *= 1.05;
    c = mix(vec3(dot(c, vec3(.2126, .7152, .0722))), c, 1.10); c = max(c - .0012, 0.);
    c = clamp((c * (2.51 * c + .03)) / (c * (2.43 * c + .59) + .14), 0., 1.);          /* film curve: black stays black */
    color = vec4(pow(c, vec3(1. / 2.2)), 1.);
}"""

# AMD FSR 1, written out for old cards too. First pass: enlarge along the edges, not across them.
EASU = """#version 130
uniform sampler2D img; uniform vec2 from, to; out vec4 color;
vec3 px(ivec2 p) { return clamp(texelFetch(img, clamp(p, ivec2(0), ivec2(from) - 1), 0).rgb, 0., 1.); }
float lum(vec3 c) { return c.g + .5 * (c.r + c.b); }
void edge(inout vec2 dir, inout float len, float w, float a, float b, float c, float d, float e) {
    float dx = d - b, lx = max(abs(d - c), abs(c - b)); dir.x += dx * w; lx = clamp(abs(dx) / max(lx, 1e-5), 0., 1.); len += lx * lx * w;
    float dy = e - a, ly = max(abs(e - c), abs(c - a)); dir.y += dy * w; ly = clamp(abs(dy) / max(ly, 1e-5), 0., 1.); len += ly * ly * w;
}
void tap(inout vec3 sum, inout float all, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c) {
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len; float d2 = min(dot(v, v), clp);
    float b = .4 * d2 - 1., a = lob * d2 - 1.; b *= b; a *= a; b = 1.5625 * b - .5625; float w = b * a; sum += c * w; all += w;
}
void main() {
    vec2 pp = gl_FragCoord.xy * from / to - .5, fp = floor(pp); pp -= fp; ivec2 o = ivec2(fp);
    vec3 b = px(o + ivec2(0,-1)), c = px(o + ivec2(1,-1)), e = px(o + ivec2(-1,0)), f = px(o), g = px(o + ivec2(1,0)), h = px(o + ivec2(2,0)),
         i = px(o + ivec2(-1,1)), j = px(o + ivec2(0,1)), k = px(o + ivec2(1,1)), l = px(o + ivec2(2,1)), n = px(o + ivec2(0,2)), q = px(o + ivec2(1,2));
    float bL = lum(b), cL = lum(c), eL = lum(e), fL = lum(f), gL = lum(g), hL = lum(h), iL = lum(i), jL = lum(j), kL = lum(k), lL = lum(l), nL = lum(n), qL = lum(q);
    vec2 dir = vec2(0.); float len = 0.;
    edge(dir, len, (1. - pp.x) * (1. - pp.y), bL, eL, fL, gL, jL); edge(dir, len, pp.x * (1. - pp.y), cL, fL, gL, hL, kL);
    edge(dir, len, (1. - pp.x) * pp.y, fL, iL, jL, kL, nL); edge(dir, len, pp.x * pp.y, gL, jL, kL, lL, qL);
    float m = dot(dir, dir); dir = m < 1. / 32768. ? vec2(1., 0.) : dir * inversesqrt(m); len = len * .5; len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y)); vec2 l2 = vec2(1. + (stretch - 1.) * len, 1. - .5 * len);
    float lob = .5 + (.21 - .5) * len, clp = 1. / lob; vec3 sum = vec3(0.); float all = 0.;
    tap(sum, all, vec2(0,-1) - pp, dir, l2, lob, clp, b); tap(sum, all, vec2(1,-1) - pp, dir, l2, lob, clp, c); tap(sum, all, vec2(-1,1) - pp, dir, l2, lob, clp, i);
    tap(sum, all, vec2(0,1) - pp, dir, l2, lob, clp, j); tap(sum, all, -pp, dir, l2, lob, clp, f); tap(sum, all, vec2(-1,0) - pp, dir, l2, lob, clp, e);
    tap(sum, all, vec2(1,1) - pp, dir, l2, lob, clp, k); tap(sum, all, vec2(2,1) - pp, dir, l2, lob, clp, l); tap(sum, all, vec2(2,0) - pp, dir, l2, lob, clp, h);
    tap(sum, all, vec2(1,0) - pp, dir, l2, lob, clp, g); tap(sum, all, vec2(1,2) - pp, dir, l2, lob, clp, q); tap(sum, all, vec2(0,2) - pp, dir, l2, lob, clp, n);
    color = vec4(clamp(sum / all, min(min(f, g), min(j, k)), max(max(f, g), max(j, k))), 1.);
}"""
# Second pass: sharpen, but never past what the neighbours allow
RCAS = """#version 130
uniform sampler2D img; uniform vec2 from, to; out vec4 color;
vec3 px(ivec2 p) { return texelFetch(img, clamp(p, ivec2(0), ivec2(from) - 1), 0).rgb; }
void main() {
    ivec2 o = ivec2(gl_FragCoord.xy); vec3 b = px(o + ivec2(0,-1)), d = px(o + ivec2(-1,0)), e = px(o), f = px(o + ivec2(1,0)), h = px(o + ivec2(0,1));
    vec3 lo = min(min(b, d), min(f, h)), hi = max(max(b, d), max(f, h));
    vec3 a = min(lo, e) / max(4. * hi, 1e-4), z = (1. - max(hi, e)) / min(4. * lo - 4., -1e-4), w = max(-a, z);
    float s = max(-.1875, min(max(w.r, max(w.g, w.b)), 0.)) * .758;                 /* same sharpness as Nival uses for games */
    color = vec4(clamp((s * (b + d + f + h) + e) / (4. * s + 1.), 0., 1.), 1.);
}"""

class Event(C.Union):
    class Key(C.Structure): _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("d", C.c_void_p), ("w", C.c_ulong), ("root", C.c_ulong),
        ("sub", C.c_ulong), ("time", C.c_ulong), ("x", C.c_int), ("y", C.c_int), ("xr", C.c_int), ("yr", C.c_int), ("state", C.c_uint), ("code", C.c_uint), ("same", C.c_int)]
    class Conf(C.Structure): _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("send", C.c_int), ("d", C.c_void_p), ("ev", C.c_ulong), ("w", C.c_ulong),
        ("x", C.c_int), ("y", C.c_int), ("width", C.c_int), ("height", C.c_int)]
    _fields_ = [("type", C.c_int), ("key", Key), ("conf", Conf), ("pad", C.c_long * 24)]
class Visual(C.Structure): _fields_ = [("visual", C.c_void_p), ("id", C.c_ulong), ("screen", C.c_int), ("depth", C.c_int)]
class Attr(C.Structure): _fields_ = [("bgpix", C.c_ulong), ("bg", C.c_ulong), ("bpix", C.c_ulong), ("border", C.c_ulong), ("bit", C.c_int), ("win", C.c_int),
    ("back", C.c_int), ("planes", C.c_ulong), ("pixel", C.c_ulong), ("under", C.c_int), ("events", C.c_long), ("no", C.c_long), ("over", C.c_int), ("cmap", C.c_ulong), ("cursor", C.c_ulong)]

def main():
    shot = sys.argv[sys.argv.index("--shot") + 1] if "--shot" in sys.argv else None
    test = "--test" in sys.argv
    best_card()
    X, G = C.CDLL("libX11.so.6"), C.CDLL("libGL.so.1")
    P, I, U, L = C.c_void_p, C.c_int, C.c_uint, C.c_ulong
    def x(lib, name, res, *a): f = getattr(lib, name); f.restype = res; f.argtypes = a; return f
    d = x(X, "XOpenDisplay", P, P)(None)
    if not d: sys.exit("no screen")
    root = x(X, "XDefaultRootWindow", L, P)(d); scr = x(X, "XDefaultScreen", I, P)(d)
    vi = x(G, "glXChooseVisual", C.POINTER(Visual), P, I, P)(d, scr, (I * 9)(4, 5, 8, 8, 9, 8, 10, 8, 0))      # RGBA, double buffer, 8 bits
    if not vi: sys.exit("this PC cannot draw 3D")
    W, H = (1920, 1080) if test else (1280, 800)
    at = Attr(); at.cmap = x(X, "XCreateColormap", L, P, L, P, I)(d, root, vi[0].visual, 0)
    at.events = 1 | 4 | 8 | 1 << 8 | 1 << 17                                                                 # keys, buttons, dragging, size
    win = x(X, "XCreateWindow", L, P, L, I, I, U, U, U, I, U, P, L, P)(d, root, 0, 0, W, H, 0, vi[0].depth, 1, vi[0].visual, 1 << 3 | 1 << 11 | 1 << 13, C.byref(at))
    name = x(X, "XStoreName", I, P, L, C.c_char_p); name(d, win, b"Nival apple")
    ctx = x(G, "glXCreateContext", P, P, P, P, I)(d, vi, None, 1); x(G, "glXMakeCurrent", I, P, L, P)(d, win, ctx)
    addr = x(G, "glXGetProcAddressARB", P, C.c_char_p); swap = x(G, "glXSwapBuffers", None, P, L)
    def gl(n, res, *a):
        p = addr(n.encode())
        if not p: sys.exit("this graphics driver is too old: " + n)
        return C.CFUNCTYPE(res, *a)(p)
    card = (gl("glGetString", C.c_char_p, U)(0x1F01) or b"?").decode().split("/")[0].split("(")[0].strip()
    F, S = C.c_float, C.c_char_p
    status, log = gl("glGetShaderiv", None, U, U, P), gl("glGetShaderInfoLog", None, U, I, P, P)
    use = gl("glUseProgram", None, U)
    def program(fragment):
        prog = gl("glCreateProgram", U)()
        for kind, text in ((0x8B31, VERTEX), (0x8B30, fragment)):
            s = gl("glCreateShader", U, U)(kind); gl("glShaderSource", None, U, I, P, P)(s, 1, (S * 1)(text.encode()), None); gl("glCompileShader", None, U)(s)
            ok = I(); status(s, 0x8B81, C.byref(ok))
            if not ok.value: b = C.create_string_buffer(4000); log(s, 4000, None, b); sys.exit("shader: " + b.value.decode())
            gl("glAttachShader", None, U, U)(prog, s)
        gl("glBindAttribLocation", None, U, U, S)(prog, 0, b"a"); gl("glLinkProgram", None, U)(prog); use(prog)
        return prog
    prog, easu, rcas = program(FRAGMENT), program(EASU), program(RCAS)
    where = gl("glGetUniformLocation", I, U, S); usize, utime, uturn, upass = (where(prog, n) for n in (b"size", b"time", b"turn", b"pass"))
    u1, u2 = gl("glUniform1f", None, I, F), gl("glUniform2f", None, I, F, F)
    one = U(); gl("glGenBuffers", None, I, P)(1, C.byref(one)); gl("glBindBuffer", None, U, U)(0x8892, one)
    gl("glBufferData", None, U, C.c_ssize_t, P, U)(0x8892, 24, (F * 6)(-1, -1, 3, -1, -1, 3), 0x88E4)
    gl("glEnableVertexAttribArray", None, U)(0); gl("glVertexAttribPointer", None, U, I, U, C.c_ubyte, I, P)(0, 2, 0x1406, 0, 0, None)
    tex, fbo = U(), U(); gl("glGenTextures", None, I, P)(1, C.byref(tex)); gl("glGenFramebuffers", None, I, P)(1, C.byref(fbo))
    bindtex, bind = gl("glBindTexture", None, U, U), gl("glBindFramebuffer", None, U, U); bindtex(0xDE1, tex)
    image = gl("glTexImage2D", None, U, I, I, I, I, I, U, U, P); par = gl("glTexParameteri", None, U, U, I); par(0xDE1, 0x2801, 0x2601); par(0xDE1, 0x2800, 0x2601)
    view, draw, finish = gl("glViewport", None, I, I, I, I), gl("glDrawArrays", None, U, I, I), gl("glFinish", None)
    blit = gl("glBlitFramebuffer", None, *([I] * 8), U, U)
    gl("glEnable", None, U)(0x0BE2); gl("glBlendFunc", None, U, U)(0x8003, 0x8004); keep = gl("glBlendColor", None, F, F, F, F)
    have, count = [0, 0], [0]
    on, off = gl("glEnable", None, U), gl("glDisable", None, U); mid, midfbo, midsize = U(), U(), [0, 0]
    gl("glGenTextures", None, I, P)(1, C.byref(mid)); gl("glGenFramebuffers", None, I, P)(1, C.byref(midfbo)); bindtex(0xDE1, mid); par(0xDE1, 0x2801, 0x2600); par(0xDE1, 0x2800, 0x2600); bindtex(0xDE1, tex)
    sizes = {q: (where(q, b"from"), where(q, b"to")) for q in (easu, rcas)}
    def present(target, rw, rh, w, h):
        """the finished picture to the screen: as it is, or enlarged with FSR"""
        if rw >= w:
            bind(0x8CA8, fbo); bind(0x8CA9, target); blit(0, 0, rw, rh, 0, 0, w, h, 0x4000, 0x2601); return
        off(0x0BE2)
        if midsize != [w, h]:
            bindtex(0xDE1, mid); image(0xDE1, 0, 0x8058, w, h, 0, 0x1908, 0x1401, None); midsize[:] = [w, h]; bind(0x8D40, midfbo)
            gl("glFramebufferTexture2D", None, U, U, U, U, I)(0x8D40, 0x8CE0, 0xDE1, mid, 0)
        for q, goal, source, a, b in ((easu, midfbo, tex, rw, rh), (rcas, target, mid, w, h)):
            use(q); bind(0x8D40, goal); view(0, 0, w, h); bindtex(0xDE1, source); u2(sizes[q][0], a, b); u2(sizes[q][1], w, h); draw(4, 0, 3)
        bindtex(0xDE1, tex); on(0x0BE2)
    def frame(w, h, scale, t, turn, share):
        rw, rh = max(16, int(w * scale)), max(16, int(h * scale))
        use(prog); bind(0x8D40, fbo)
        if have != [rw, rh]:
            image(0xDE1, 0, 0x881A, rw, rh, 0, 0x1908, 0x1406, None); have[:] = [rw, rh]; share = 1.
            gl("glFramebufferTexture2D", None, U, U, U, U, I)(0x8D40, 0x8CE0, 0xDE1, tex, 0)
        view(0, 0, rw, rh); u2(usize, rw, rh); u1(utime, t); u1(uturn, turn); count[0] += 1; u1(upass, count[0]); keep(0, 0, 0, share); draw(4, 0, 3)
        return rw, rh
    if shot:
        t = float(os.environ.get("APPLE_TIME", "3")); 
        for k in range(int(os.environ.get("APPLE_PASSES", "48"))): rw, rh = frame(W, H, float(os.environ.get("APPLE_SCALE", "1")), t, t * .45, 1. / (k + 1)); finish()
        small = [U(), U()]; gl("glGenTextures", None, I, P)(1, C.byref(small[0])); gl("glGenFramebuffers", None, I, P)(1, C.byref(small[1]))
        bindtex(0xDE1, small[0]); image(0xDE1, 0, 0x8058, W, H, 0, 0x1908, 0x1401, None); bind(0x8CA9, small[1])
        gl("glFramebufferTexture2D", None, U, U, U, U, I)(0x8CA9, 0x8CE0, 0xDE1, small[0], 0); bindtex(0xDE1, tex); present(small[1], rw, rh, W, H)
        bind(0x8CA8, small[1]); buf = C.create_string_buffer(W * H * 3); gl("glPixelStorei", None, U, I)(0xD05, 1)
        gl("glReadPixels", None, I, I, I, I, U, U, P)(0, 0, W, H, 0x1907, 0x1401, buf)
        rows = [buf.raw[y * W * 3:(y + 1) * W * 3] for y in range(H - 1, -1, -1)]
        open(shot, "wb").write(b"P6\n%d %d\n255\n" % (W, H) + b"".join(rows)); print("drawn by", card); return
    def pace(n):
        for f in ("glXSwapIntervalEXT", "glXSwapIntervalMESA"):
            p = addr(f.encode())
            if p and f.endswith("EXT"): C.CFUNCTYPE(None, P, L, I)(p)(d, win, n)
            elif p: C.CFUNCTYPE(I, U)(p)(n)
    pace(0)                                          # never wait for the screen
    wm = L(x(X, "XInternAtom", L, P, C.c_char_p, I)(d, b"WM_DELETE_WINDOW", 0)); x(X, "XSetWMProtocols", I, P, L, P, I)(d, win, C.byref(wm), 1)
    x(X, "XMapRaised", I, P, L)(d, win); pending, nxt = x(X, "XPending", I, P), x(X, "XNextEvent", I, P, P); sym = x(X, "XLookupKeysym", L, P, I)
    ev = Event(); scale = 1.; turn = 0.; grab = None; second = False; first = 0.; slow = True; start_count = 0.; start = last = mark = time.monotonic(); n = total = 0; best = 0.; settled = 0; before = start
    while True:
        while pending(d):
            nxt(d, C.byref(ev))
            if ev.type == 2 and sym(C.byref(ev), 0) in (0xff1b, 0x71): return
            if ev.type == 2 and sym(C.byref(ev), 0) == 0x75: scale = 1. if scale < 1. else 2 / 3; slow = False
            if ev.type == 33: return
            if ev.type == 22 and not test: W, H = max(ev.conf.width, 64), max(ev.conf.height, 64)
            if ev.type == 4 and ev.key.code == 1: grab = ev.key.x
            if ev.type == 5 and ev.key.code == 1: grab = None
            if ev.type == 6 and grab is not None: turn += (ev.key.x - grab) * .008; grab = ev.key.x
        t = time.monotonic()
        if grab is None: turn += min(t - last, .1) * .45
        last = t
        if test: scale = 2 / 3 if second else 1.
        dt = max(t - before, .0005); before = t                                          # about 25 ms of light, like a camera
        rw, rh = frame(W, H, scale, t - start, turn, max(.05, min(1., 1 - math.exp(-dt / .025))))
        present(0, rw, rh, W, H); swap(d, win); n += 1; total += 1
        if t - mark >= .5:
            if total == n and test: total, start_count = 0, t                                             # the first half second is loading
            fps = n / (t - mark); mark, n = t, 0
            name(d, win, ("Nival apple  -  %s  -  %d FPS  -  %s" % (card, round(fps), "FSR upscaling ON, from %dx%d" % (rw, rh) if rw < W else "upscaling off") + ("" if test else "  (press U)")).encode())
            if not test:
                if fps < 45 and slow: scale = 2 / 3 if scale == 1. else max(.4, scale * .85)          # slow cards upscale by themselves
        if test and t - start > (4.5 if not second else 4.):
            speed = total / max(t - start_count, .01)
            if second:
                print("%s: %d FPS, %d with upscaling (%dx%d)" % (card, round(first), round(speed), W, H)); return
            first, second, total, n, start, mark, start_count = speed, True, 0, 0, t, t, t

main()
