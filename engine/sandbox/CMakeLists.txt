# The C++ Engine Sandbox executable (task E3): `retreat_sandbox`, run by the C++ verify lane
# (`scripts/verify/<stem>.cmds`) natively and, built for the web, by `scripts/web/build_web.mjs --cpp`. What it does is
# the library `retreat_engine_sandbox`.
add_executable(retreat_sandbox src/main.cpp)
retreat_engine_sandbox_app(retreat_sandbox)
