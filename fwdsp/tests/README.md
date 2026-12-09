# Worker integration tests

Run `make test-worker` in librustyrig. These tests use the built `fwdsp-worker`, not an application checkout's removed `bin/fwdsp`. The codec and switching fixtures read configured client/server pipelines from sibling rrpk source checkouts; use `RRCLIENT_TEST_CONFIG`, `RRSERVER_CONFIG`, and `RRSERVER_PIPELINES_CONFIG` to override. Install the appropriate GStreamer codec plugins and development headers for the extended tests. The normal `make test` remains the headless runtime and DSP-manager test suite.
