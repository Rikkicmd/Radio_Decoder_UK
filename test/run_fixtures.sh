#!/bin/sh
# usage: run_fixtures.sh DECODE_FILE DSD_NEO_IQ_DIR DSDCC_SAMPLES_DIR
D=$1; Q=$2; S=$3
{
for f in dmr_voice dpmr; do echo "$D $Q/$f.iq cu8inv 48000"; done
for f in dmr_voice_synth dmr_bs_weak dstar m17 m17_lsf_weak ysf nxdn48 nxdn48_synth nxdn96 nxdn96_synth nxdn96_weak dpmr_synth p25p1_c4fm_vc p25p1_c4fm_cc p25p1_c4fm_no_hdu_synth; do echo "$D $Q/$f.iq cu8 48000"; done
for f in dmr_it_8 dstar_f1zil_1 dstar_f1zil_2 ysf_f5zoo dpmr; do echo "$D $S/$f.dis dis 48000"; done
echo "$D 600 noise 48000"
} | xargs -P4 -I{} sh -c '{} > /tmp/fx.$$ 2>&1; cat /tmp/fx.$$; rm /tmp/fx.$$'
