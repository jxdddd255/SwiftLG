#!/usr/bin/env bash
# Optional two-pass build for the benchmark. Keep compiler profiles out of the source tree.
set -e
cd "$(dirname "$0")"
export TMPDIR="$PWD"
py=$(command -v python3)
export OMP_THREAD_LIMIT=8
limit="${SWIFTLG_CPUS:-0-7}"
flags=(-std=c++14 -march=native -fno-math-errno -falign-functions=32 -falign-loops=16 -pthread -DLEMON_ONLY_TEMPLATES -Iutil/native/vendor -include util/native/cxx14_compat.hpp -O3 -DNDEBUG -fno-semantic-interposition -Wl,-Bsymbolic-functions)
mkdir -p util/bin
profile=$(mktemp -d "$PWD/util/bin/pgo.XXXXXXXX")
flags+=("-fprofile-dir=$profile")
build(){
 for name in reader:reader channel_geometry:channel_geometry nearest_channels:nearest_channels slots:libslots_memory tail_return:tail_return joint_pins:libjoint_shared row_refine:row_refine polish:polish legalize:legalize; do
  kernel=${name%:*}; out=${name#*:}
  extra=(-fPIC -shared)
  if [ "$kernel" = legalize ];then extra=();else out="$out.so";fi
  taskset -c "$limit" g++ "${flags[@]}" "${extra[@]}" "$@" util/native/"$kernel".cpp -o util/bin/"$out" &
  jobslist+=("$!")
  if [ "${#jobslist[@]}" = 4 ];then for j in "${jobslist[@]}"; do wait "$j";done; jobslist=();fi
 done
 for j in "${jobslist[@]}";do wait "$j";done
 jobslist=()
}
jobslist=()
build -fprofile-generate
echo "Collecting compiler profiles in $profile"
for i in contest16/des_perf_b_md1 external18/asap7_tage_update_mbff external18/chiplet_noc_pd3_v1; do
 taskset -c "$limit" "$py" run.py --case "${i#*/}" --input-root input --output-root "$profile/training" > /dev/null
done

build -fprofile-use -fprofile-correction -Wno-coverage-mismatch -finline-limit=900
