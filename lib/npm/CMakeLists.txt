# npm dependency bundles (build-time, esbuild).
#
# Products (build/npm/bundles):
#   minimatch.js, acorn.js, temporal.js, manifest.json
#
# The bundles are consumed by the corresponding builtin modules; npm install
# and esbuild run only when the script or outputs are missing.
jsrt_component(npm)

set(NPM_BUNDLE_DIR "${RUNTIME_ROOT_DIR}/build/npm/bundles")
set(NPM_BUNDLE_SCRIPT "${RUNTIME_ROOT_DIR}/tools/npm/build-bundles.sh")
set(NPM_BUNDLES
  "${NPM_BUNDLE_DIR}/minimatch.js"
  "${NPM_BUNDLE_DIR}/acorn.js"
  "${NPM_BUNDLE_DIR}/acorn_typescript.js"
  "${NPM_BUNDLE_DIR}/temporal.js"
  "${NPM_BUNDLE_DIR}/manifest.json")

add_custom_command(
  OUTPUT ${NPM_BUNDLES}
  COMMAND bash "${NPM_BUNDLE_SCRIPT}" "${NPM_BUNDLE_DIR}"
  DEPENDS "${NPM_BUNDLE_SCRIPT}"
  COMMENT "Bundling npm dependencies (minimatch, acorn, @js-temporal/polyfill)"
  VERBATIM)

add_custom_target(jsrt_npm_bundles ALL DEPENDS ${NPM_BUNDLES})
