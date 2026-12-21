import { defineConfig } from "vite";
import { fileURLToPath, URL } from "node:url";
import devtoolsJson from "vite-plugin-devtools-json";
import tailwindcss from "@tailwindcss/vite";
import { svelte } from "@sveltejs/vite-plugin-svelte";
import { router } from "sv-router/vite-plugin";
import compression from "vite-plugin-compression2";
import { execSync } from "node:child_process";

export default defineConfig(({ mode }) => {
  const isDev = mode === "development";
  const version : string = execSync('git rev-parse --short=16 HEAD').toString().trim();

  return {
    plugins: [
      // Inline component styles too: the classic board's HTTP task cannot reliably
      // serve the app bundle and a separate stylesheet together on a cold cache.
      svelte({ compilerOptions: { css: 'injected' } }),
      router({
        path: "src/routes",
        allLazy: false,
        js: false,
      }),
      tailwindcss(),
      ...(isDev ? [devtoolsJson()] : []),
      compression({
        algorithms: [['gzip', { level: 9 }]],
        deleteOriginalAssets: true
      })
    ],
    define: { __DEV__: isDev, __VERSION__: JSON.stringify(version) },
    resolve: {
      alias: {
        "@": fileURLToPath(new URL("./src", import.meta.url)),
        "$lib": fileURLToPath(new URL("./src/lib", import.meta.url)),
      },
    },
    build: {
      // One JS bundle + one CSS file instead of five parallel module requests: the
      // board's single httpd task serves assets slowly under load, and iOS Safari
      // treats a reset/aborted module fetch as a page-load failure. jsQR stays lazy.
      modulePreload: false,
      cssMinify: 'lightningcss',
      minify: 'oxc',
      target: 'es2020',
      rolldownOptions: {
        output: {
          codeSplitting: {
            minSize: 10000,
            groups: [
              {
                // jsQR is ~46 kB gzipped and only the EQIVA pairing photo flow needs
                // it (dynamic import in qrDecode.ts), so keep it in its own lazy
                // chunk; everything else ships as one initial bundle.
                name: 'jsqr',
                test: /node_modules\/jsqr\//,
                priority: 3,
              }
            ],
          },
          minify: true,
          polyfillRequire: false,
        }
      }
    },
    esbuild: {
      drop: isDev ? [] : ['console', 'debugger'],
      legalComments: 'none',
    },
    server: {
      proxy: {
        "/certificates": "http://localhost:8000",
        "/config": "http://localhost:8000",
        "/eth_get_config": "http://localhost:8000",
        "/nfc_get_presets": "http://localhost:8000",
        "/ws": { target: "ws://localhost:8000", ws: true },
        "/captive_portal_config": "http://localhost:8000"
      },
    },
  };
});
