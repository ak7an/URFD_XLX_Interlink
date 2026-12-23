#!/bin/sh
set -eu

repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
reflector_dir="$repo_dir/reflector"
test_binary="${TMPDIR:-/tmp}/ysf_native_gm_test"

make -C "$reflector_dir" -j2

objects=
for object in "$reflector_dir"/*.o; do
	case "$object" in
		*/Main.o) ;;
		*) objects="$objects $object" ;;
	esac
done

${CXX:-g++} -W -Werror -std=c++17 -DNO_DHT -I"$reflector_dir" \
	"$repo_dir/tests/ysf_native_gm_test.cpp" $objects -pthread -lcurl -o "$test_binary"
if [ "$#" -ne 0 ]; then
	"$test_binary" "$@"
	exit
fi

"$test_binary"
"$test_binary" "$repo_dir/tests/fixtures/ysf-gm-single.hex" 1
"$test_binary" "$repo_dir/tests/fixtures/ysf-gm-complete.hex" 4
"$test_binary" "$repo_dir/tests/fixtures/ysf-gm-captured.hex" 4 expire-incomplete
