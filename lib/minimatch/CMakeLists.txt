# minimatch builtin module backed by a build-time npm bundle.
#
# Products (build/minimatch/):
#   lib/libjsrt_minimatch.a
include(BundleModule)
jsrt_bundle_module(minimatch "${RUNTIME_ROOT_DIR}/build/npm/bundles/minimatch.js")
