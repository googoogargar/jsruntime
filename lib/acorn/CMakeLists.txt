# acorn builtin module backed by a build-time npm bundle.
#
# Products (build/acorn/):
#   lib/libjsrt_acorn.a
include(BundleModule)
jsrt_bundle_module(acorn "${RUNTIME_ROOT_DIR}/build/npm/bundles/acorn.js")
