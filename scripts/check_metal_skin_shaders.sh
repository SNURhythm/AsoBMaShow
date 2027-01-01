# Shared by the iOS and macOS artifact audit scripts.
check_metal_skin_shaders() {
  local root="$1" programs vertex fragment shader path
  programs="$(dirname "${BASH_SOURCE[0]}")/skin_shader_programs.txt"
  [ -s "${programs}" ] || fail "Metal skin shader program list is missing or empty"
  while read -r vertex fragment; do
    for shader in "${vertex}" "${fragment}"; do
      path="shaders/metal/${shader}.bin"
      [ -f "${root}/${path}" ] || fail "Metal skin shader is missing: ${path}"
      [ -s "${root}/${path}" ] || fail "Metal skin shader is empty: ${path}"
    done
  done < "${programs}"
}
