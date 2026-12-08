#version 450
/*
 * Simplified moisture per-cell rate/update compute shader (D4 scaffold).
 * One invocation per grid cell. Host dispatches (ceil(n/256),1,1) workgroups per step.
 *
 * This is a simplified kernel: it applies rate/update given precomputed
 * w_adv, w_sat, div_out, oro_rate. The host handles advection/mass-rebalance
 * (or a second pass). Full GPU port would move those passes into shaders too.
 */
layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;

layout(std430, binding = 0) buffer WCur    { double w_cur[]; };
layout(std430, binding = 1) buffer WAdv    { double w_adv[]; };
layout(std430, binding = 2) buffer WSat    { double w_sat[]; };
layout(std430, binding = 3) buffer DivOut  { double div_out[]; };
layout(std430, binding = 4) buffer OroRate { double oro_rate[]; };
layout(std430, binding = 5) buffer IsWater { uint   is_water[]; }; /* 0/1 per cell */
layout(std430, binding = 6) buffer PLs     { double p_ls[]; };
layout(std430, binding = 7) buffer PConv   { double p_conv[]; };
layout(std430, binding = 8) buffer POro    { double p_oro[]; };
layout(std430, binding = 9) buffer Evap    { double evap[]; };

layout(push_constant) uniform Params {
    uint n;
    double dt_seconds;
    double convergence_k;
} pc;

const double TAU_CLOUD_S = 6000.0;
const double TAU_CONV_S  = 21600.0; /* 6h */
const double W_CRIT_FRACTION = 0.8;
const double EVAP_TIMESCALE_S = 43200.0; /* 12h */

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= pc.n) return;

    double wc = w_cur[idx];
    double ws = w_sat[idx];
    double p_ls_step = (wc > ws) ? ((wc - ws) / TAU_CLOUD_S) : 0.0;
    double w_crit = W_CRIT_FRACTION * ws;
    double p_conv_th = (wc > w_crit) ? ((wc - w_crit) / TAU_CONV_S) : 0.0;
    double conv = (-div_out[idx] > 0.0) ? (-div_out[idx]) : 0.0;
    double p_conv_step = p_conv_th + pc.convergence_k * conv;
    double e_rate = 0.0;
    if (is_water[idx] != 0u) {
        double deficit = ws - wc;
        e_rate = (deficit > 0.0) ? (deficit / EVAP_TIMESCALE_S) : 0.0;
    }
    double oro = oro_rate[idx];

    w_cur[idx] = w_adv[idx] + pc.dt_seconds * (e_rate - p_ls_step - p_conv_step - oro);
    p_ls[idx] += pc.dt_seconds * p_ls_step;
    p_conv[idx] += pc.dt_seconds * p_conv_step;
    p_oro[idx] += pc.dt_seconds * oro;
    evap[idx] += pc.dt_seconds * e_rate;
}
