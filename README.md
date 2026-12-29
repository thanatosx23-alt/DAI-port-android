Phase 3 test build of the DAI Mobile Android app (no game files or game code inside).
SHA-256 5c362948fc1eba4e95a7a0929cfc274d58e27d56dd8b6eca46214790478a0eed

dai-android-debug-profile.apk: main build + profiler (DAI_PROFILE=1000) + a submission every 64 draws (DAI_SUBMIT_EVERY_DRAWS=64).
SHA-256 9949ed3220df324704ce518a8db9dae8c70154297b2722970570c76b67268c9d

da2-mobile-debug.apk: DA2 Mobile 0.3.10-alpha (alpha; extracts your own DA2 disc image, DLC and Title Update 3 and makes the game code on the phone; no game files or game code inside). What you need: docs/DA2-MOBILE.md on branch claude/project-thread-v6uwom.
SHA-256 7ffb26d48eddb5f39b8cc1e7786170e26c25547c1fbc6da7e898ca22fbb5ea68

da2-mobile-release.apk: DA2 Mobile 0.3.25-alpha (7 game languages, whole app translated), signed release build (app id prod.da2recompandroid.duo; installs beside the debug test app; no game files or game code inside). SHA-256 4f2bc8594087c9016a627c44ee49d125f4b95adae4bb500c69ae32460a7f8aed.
SHA-256 825ce6bce244540d281a5ea845bcc7623320f9881f667c27d4bc82bbd0232b57
Signer SHA-256 cae8373fadf1f82d35faf6352979b37f412b414b6c0b7199a42c77327e2b48da

da2-mobile-release-soundtest.apk: DA2 Mobile 0.3.27-alpha signed release test: richer performance overlay (CPU, GPU, RAM, temperatures, 0.1% low, graph, 4 layouts; bar fits the screen). SHA-256 3cbb5f5dd13a4fe2008df97fe4dc95c32081399167294a79c719d7e44fbd5ee7.
SHA-256 28667d09db0811f863591d5396293363051760ced24d635886e5d8ac4984fb75
dai-android-debug-rexglue-test.apk: main build + small resolves deferred and given last frame's data first (DAI_READBACK_SMALL_DEFER=1, DAI_READBACK_SMALL_PREVIOUS=1).
