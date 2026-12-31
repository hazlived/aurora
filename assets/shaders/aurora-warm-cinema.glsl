//!HOOK MAIN
//!DESC Aurora Warm Cinema Grade
//!BIND HOOKED

vec4 hook() {
    vec4 c = HOOKED_tex(HOOKED_pos);
    c.r = min(1.0, c.r * 1.04);
    c.b = c.b * 0.94;
    return c;
}
