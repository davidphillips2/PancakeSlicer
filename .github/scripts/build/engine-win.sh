configure() {
  export PATH="$(dirname "$(command -v cl)"):$PATH"
  cmake -S engine -B build-native -G 'Ninja Multi-Config' -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl "${common[@]}" \
    -DSLIC3R_MSVC_PDB=OFF
}
