/* Shared by the setup, upgrade and onboarding tests: named checks, a recorded
 * setup envelope, and one rendered frame as text. The including test names the
 * fixture directory. The functions are inline because not every test uses all
 * of them. */
#include "../../src/tui/internal.h"
#include "../../src/tui/../hydra_statistics.h"
#include "../../src/tui/setup_flow.h"

static int failures;
static const char *fixtures;

static inline void check(bool ok, const char *name) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) failures++;
}

static inline bool load_envelope(const char *name, struct setup_envelope *e, int exit_status) {
    char path[4096], *text = malloc(1024 * 1024);
    FILE *f;
    size_t n;
    bool ok;
    snprintf(path, sizeof(path), "%s/%s", fixtures, name);
    f = fopen(path, "rb");
    if (!f || !text) { if (f) fclose(f); free(text); return false; }
    n = fread(text, 1, 1024 * 1024 - 1, f);
    fclose(f);
    ok = !setup_envelope_parse(e, text, n, exit_status);
    free(text);
    return ok;
}

static inline bool render_capture(struct app *app, char *out, size_t size) {
    FILE *capture = tmpfile();
    int saved = dup(STDOUT_FILENO);
    size_t n;
    if (!capture || saved < 0) {
        if (capture) fclose(capture);
        if (saved >= 0) close(saved);
        return false;
    }
    fflush(stdout);
    dup2(fileno(capture), STDOUT_FILENO);
    render(app, 1, true);
    fflush(stdout);
    dup2(saved, STDOUT_FILENO); close(saved);
    if (fseek(capture, 0, SEEK_SET)) { fclose(capture); return false; }
    n = fread(out, 1, size - 1, capture);
    out[n] = '\0';
    fclose(capture);
    return n > 0;
}
