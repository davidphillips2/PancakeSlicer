configure() {
  cmake -S engine -B build-native -G 'Ninja Multi-Config' -DSLIC3R_FAST_LINKER=ON "${common[@]}"
}
