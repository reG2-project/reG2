# naett in reG2

Vendored copy of [naett](https://github.com/erkkah/naett) (MIT, see `LICENSE`), the system's own HTTP client on each
platform: WinHTTP on Windows, `HttpURLConnection` on Android, `NSURLSession` on macOS, libcurl (loaded with `dlopen`)
on Linux. reG2 uses it for the server list (`port/net/server_list.cpp`) and the update check.

Upstream naett has been dormant since April 2024. The maintained copy is PPSSPP's, `ext/naett-lib` in
[hrydgard/ppsspp](https://github.com/hrydgard/ppsspp): this one is that copy as of PPSSPP commit
`aa2a55c883d1a75cdf6441f9fcb94df6d2dddd05` (2026-10-16). `README-ppsspp.md` lists PPSSPP's changes to upstream.

## Local changes

Each is marked `reG2:` in the code. To update, take PPSSPP's `ext/naett-lib` again and keep the ones it doesn't have.

- `src/naett_android.c`: a read timeout (3 times the request's timeout), so a server that stops sending can't hold
  the worker forever; an answer that isn't HTTP is a protocol error; an error answer without a body keeps its status;
  the connection is closed when the request ends, so a request stopped early doesn't keep the server sending.
- `src/naett_linux.c`: every finished transfer of a round is handled, not one per round; a failed transfer (timeout,
  aborted write, TLS) is an error whatever status came first; redirects to HTTPS only, at most 5; a read timeout
  (under 1 byte/s for the timeout's length fails), as on the other backends.
- `src/naett_win.c`: the system's proxy settings (`WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY`, Windows 8.1 and later),
  without a proxy on older Windows.
