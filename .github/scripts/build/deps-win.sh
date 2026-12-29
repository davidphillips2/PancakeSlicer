# Ninja with cl from the MSVC developer environment: the Visual Studio generator builds the dependencies one at a time.
configure() {
  export PATH="$(dirname "$(command -v cl)"):$PATH"
  cmake -S engine/deps -B engine/deps/build -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DDEPS_ARCH=x64 \
    -DCMAKE_BUILD_TYPE=Release -DSLIC3R_GUI=OFF
}
has() { [ -d "engine/deps/build/$1-prefix" ]; }
