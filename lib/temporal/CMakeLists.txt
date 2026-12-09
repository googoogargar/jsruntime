# temporal builtin module backed by a build-time npm bundle.
#
# Products (build/temporal/):
#   lib/libjsrt_temporal.a
include(BundleModule)
jsrt_bundle_module(temporal "${RUNTIME_ROOT_DIR}/build/npm/bundles/temporal.js")
