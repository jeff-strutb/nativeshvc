#!/bin/sh
# Compiles the programs every backend runs (rr.h) from one GLSL source each,
# and writes them into ../vulkan/rr_spv.h (SPIR-V), ../metal/rr_msl.h (MSL),
# ../d3d12/rr_dxil.h (DXIL) and ../d3d11/rr_hlsl.h (HLSL for shader model 5.0,
# which the D3D11 renderer compiles to DXBC when it opens: dxc makes no DXBC),
# which are checked in: building a game needs no shader compiler. Run after
# editing these or ../../engine/shaders.
# Needs glslangValidator, spirv-cross and dxc (DXC names it; else the one in
# build/tools/dxc, git-ignored). Without dxc, rr_dxil.h is left as it was (so
# stale: the D3D12 renderer needs it rebuilt) and the script says so.
set -e
cd "$(dirname "$0")"
here=$(pwd)
engine=$here/../../engine/shaders
# the picture shaders, a directory each
cathode=$here/cathode
if [ -z "$DXC" ] && ! command -v dxc >/dev/null && [ -x "$here/../../../build/tools/dxc/bin/dxc" ]; then
  DXC=$here/../../../build/tools/dxc/bin/dxc
fi
DXC=${DXC:-dxc}
have_dxc=1
command -v "$DXC" >/dev/null || have_dxc=
[ -n "$have_dxc" ] || echo "shaders/build.sh: warning: dxc is not installed: $here/../d3d12/rr_dxil.h is left as it was, out of date" >&2
# in rr.h's order: the engine's programs (engine/shaders/programs.h), then the renderer's own, then the engine's later ones
programs="$engine/fill $engine/tiles $engine/blocks $engine/mode7 $engine/sprites $engine/image $engine/list $engine/lines $engine/field $engine/plane $engine/tint $engine/overlay $engine/placed $engine/tiles_solid $engine/sprites_solid $engine/sprites_p2 $engine/sprites_solid_p2 $engine/list_mesh $engine/straight $here/show $here/mips $here/mips_layer $engine/image_dots $cathode/lines $cathode/video $cathode/gun $cathode/glass $cathode/screen $here/show_peel $cathode/veil $cathode/dots $cathode/weave $cathode/wave $cathode/laid $cathode/woven $cathode/tube"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
spv=$here/../vulkan/rr_spv.h
msl=$here/../metal/rr_msl.h
dxil=$here/../d3d12/rr_dxil.h
hlsl=$here/../d3d11/rr_hlsl.h
echo "/* rr_spv.h: the SPIR-V of the renderer's programs, written by shaders/build.sh: do not edit. */" > "$spv"
echo "/* rr_msl.h: the MSL of the renderer's programs, written by shaders/build.sh: do not edit. */" > "$msl"
echo "/* rr_hlsl.h: the HLSL (shader model 5.0) of the renderer's programs, written by shaders/build.sh: do not edit. */" > "$hlsl"
[ -z "$have_dxc" ] || echo "/* rr_dxil.h: the DXIL of the renderer's programs, written by shaders/build.sh: do not edit. */" > "$dxil"
n=0
for p in $programs; do
  name=$(basename "$p")
  case $p in "$cathode"/*) name=cathode/$name ;; esac
  for st in vert frag; do
    src=$p.$st
    # a program with no vertex stage of its own (tiles_solid, sprites_solid) shares its parent's, named before the first underscore
    [ -f "$src" ] || src=${p%%_*}.$st
    # a picture shader's cover their target, as show does
    [ -f "$src" ] || src=$here/show.$st
    s=vs; t=vs_6_0; d=
    [ $st = frag ] && { s=fs; t=ps_6_0; d=-DFRAG; }
    v=k_${n}_$s
    glslangValidator -V $d -I"$engine" --vn "$v" -o "$tmp/$v.h" "$src" > /dev/null
    glslangValidator -V $d -I"$engine" -o "$tmp/$v.spv" "$src" > /dev/null
    sed -n '/^const uint32_t/,$p' "$tmp/$v.h" | sed 's/^const/static const/' >> "$spv"
    # Metal's with 16-bit numbers where a program says they do (cathode.glsl mid), which Apple's GPUs work faster in
    glslangValidator -V $d -DHALVES -I"$engine" -o "$tmp/$v.half" "$src" > /dev/null
    spirv-cross "$tmp/$v.half" --msl --msl-version 20100 --msl-decoration-binding > "$tmp/$v.metal"
    (cd "$tmp" && printf '\0' >> "$v.metal" && cp "$v.metal" "$v" && xxd -i "$v") | sed 's/^unsigned char/static const char/; s/^unsigned int.*$//' >> "$msl"
    spirv-cross "$tmp/$v.spv" --hlsl --shader-model 50 > "$tmp/$v.hlsl50"
    (cd "$tmp" && printf '\0' >> "$v.hlsl50" && cp "$v.hlsl50" "$v" && xxd -i "$v") | sed 's/^unsigned char/static const char/; s/^unsigned int.*$//' >> "$hlsl"
    [ -n "$have_dxc" ] || continue
    spirv-cross "$tmp/$v.spv" --hlsl --shader-model 60 > "$tmp/$v.hlsl"
    "$DXC" -T $t -E main -Fo "$tmp/${v}_dxil" "$tmp/$v.hlsl" > /dev/null
    (cd "$tmp" && mv "${v}_dxil" "$v" && xxd -i "$v") | sed 's/^unsigned char/static const unsigned char/; s/^unsigned int.*$//' >> "$dxil"
  done
  echo "/* $n: $name */" >> "$spv"
  n=$((n + 1))
done
# Vulkan's alone: tile layers, mosaic and Mode 7's plane as rectangles, for the GPUs that lose their instances (rr_vulkan.c, powervr)
for p in tiles_flat blocks_flat plane_flat; do
  for st in vert frag; do
    s=vs; d=
    [ $st = frag ] && { s=fs; d=-DFRAG; }
    glslangValidator -V $d -I"$engine" --vn "k_${p}_$s" -o "$tmp/flat.h" "$engine/$p.$st" > /dev/null
    sed -n '/^const uint32_t/,$p' "$tmp/flat.h" | sed 's/^const/static const/' >> "$spv"
  done
done
for f in "$spv" "$msl" "$dxil" "$hlsl"; do
  [ "$f" != "$dxil" ] || [ -n "$have_dxc" ] || continue
  {
    echo "#define RR_PROGRAM_TABLE \\"
    i=0
    while [ $i -lt $n ]; do
      echo "    { k_${i}_vs, sizeof k_${i}_vs, k_${i}_fs, sizeof k_${i}_fs }, \\"
      i=$((i + 1))
    done
    echo
  } >> "$f"
done
