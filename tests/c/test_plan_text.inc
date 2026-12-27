/* What the approver reads: no byte of the plan's own text may reach the
 * terminal as a command, or start a line of its own. */
static char *captured(void (*print)(json_object *), json_object *value) {
    FILE *file = tmpfile(); int saved = dup(STDOUT_FILENO); char *text; size_t n;
    assert(file && saved >= 0 && !fflush(stdout) && dup2(fileno(file), STDOUT_FILENO) >= 0);
    print(value);
    assert(!fflush(stdout) && dup2(saved, STDOUT_FILENO) >= 0 && !close(saved));
    assert((text = calloc(1, 65536)) && !fseek(file, 0, SEEK_SET));
    n = fread(text, 1, 65535, file); assert(n && !fclose(file));
    return text;
}
static void print_preview(json_object *compiled) { assert(!plan_preview(compiled, stdout)); }
static void shown_safely(char *text) {
    assert(strstr(text, "hidden?[2J?[1A done") && strstr(text, "rule??31m Checks: forged ???end"));
    assert(!strchr(text, 27) && !strstr(text, "\xC2\x9B") && !strstr(text, "\xE2\x80\xAE") && !strstr(text, "\nChecks: forged"));
    free(text);
}
static void printed_text_cases(void) {
    json_object *compiled = json_object_new_object(), *plan = fixture(), *source = json_object_new_object(), *summary;
    char block[] = "one\ntwo\t\x1b[2J\x7f";
    f_string_add(json_object_array_get_idx(f_field(plan, "requirements"), 0), "criterion", "hidden\x1b[2J\x1b[1A done");
    f_string_add(json_object_array_get_idx(f_field(plan, "checks"), 0), "definition", "rule\xC2\x9B" "31m\nChecks: forged \xE2\x80\xAE" "end");
    json_object_object_add(compiled, "schema_version", json_object_new_int(1)); f_string_add(compiled, "compiler", PLAN_COMPILER);
    json_object_object_add(compiled, "plan", plan); json_object_object_add(compiled, "policy", plan_read("tests/fixtures/plan/policy.json"));
    f_string_add(source, "root", "/r"); f_string_add(source, "commit", "c");
    f_string_add(source, "sha256", "0000000000000000000000000000000000000000000000000000000000000000");
    json_object_object_add(compiled, "source", source); json_object_object_add(compiled, "data", f_parse("{\"inputs\":{}}"));
    shown_safely(captured(print_preview, compiled));
    assert((summary = plan_summary(compiled)));
    shown_safely(captured(plan_summary_text, summary));
    json_object_put(summary); json_object_put(compiled);
    plan_clean(block, true); assert(!strcmp(block, "one\ntwo ?[2J?"));
}
/* A command that runs again in a review round is approved in full, however
 * long it is. */
static void long_command_cases(void) {
    json_object *compiled = json_object_new_object(), *policy = review_policy(), *plan, *summary, *rows, *again;
    char command[3001], draft[3400];
    const char *text;
    memset(command, 'x', sizeof(command) - 1); command[sizeof(command) - 1] = '\0';
    assert(!f_format(draft, sizeof(draft), "[{\"id\":\"implement\",\"agent\":\"x\",\"profile\":\"codex\"},{\"id\":\"check\",\"run\":[\"make\",\"%s\",\"the-end\"]},"
                     "{\"id\":\"look\",\"review\":\"ok?\",\"profile\":\"claude\",\"needs\":[\"implement\"]}]", command));
    f_int_add(f_field(policy, "envelope"), "timeout_seconds", 86400); f_int_add(f_field(policy, "envelope"), "max_heads", 8);
    plan = lowered_ok(with_steps(draft), policy);
    json_object_object_add(compiled, "schema_version", json_object_new_int(1)); f_string_add(compiled, "compiler", PLAN_COMPILER);
    json_object_object_add(compiled, "plan", plan); json_object_object_add(compiled, "policy", policy);
    json_object_object_add(compiled, "source", f_parse("{\"root\":\"/r\",\"commit\":\"c\",\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\"}"));
    json_object_object_add(compiled, "data", f_parse("{\"inputs\":{}}"));
    assert((summary = plan_summary(compiled)));
    rows = f_field(summary, "steps"); assert((again = plan_find(rows, "check-2")));
    text = f_string(again, "text");
    assert(!strncmp(text, "Only if the commit changed since step check: Runs make xxx", 58) && strstr(text, " the-end on ") && strstr(text, ", for at most "));
    json_object_put(summary); json_object_put(compiled);
}
/* A later page that cannot be read makes the whole answer unread: what it
 * held may have failed. */
static char checks_directory[F_PATH];
static void print_verdict(json_object *unused) {
    char *argv[] = {(char *)"checks-verdict", (char *)"0000000000000000000000000000000000000000", checks_directory};
    (void)unused;
    assert(!plan_checks_verdict_cli(3, argv));
}
static void expect_pages(const char *second, const char *verdict) {
    char path[F_PATH], word[64], *text;
    assert(!f_path(path, sizeof(path), checks_directory, "runs-2") && !f_write(path, second, strlen(second), true));
    text = captured(print_verdict, NULL);
    assert(!f_format(word, sizeof(word), "\"%s\"", verdict));
    if (!strstr(text, word)) fprintf(stderr, "expected %s: %s\n", verdict, text);
    assert(strstr(text, word));
    free(text);
}
static void checks_pages_cases(void) {
    static const char none[] = "{\"total\":0,\"rows\":[]}", one[] = "{\"total\":1,\"rows\":[{\"name\":\"a\",\"status\":\"completed\",\"conclusion\":\"success\"}]}";
    static const char *const names[] = {"suites", "statuses", "runs"};
    char path[F_PATH];
    assert(!f_path(checks_directory, sizeof(checks_directory), f_home, "pages") && !f_mkdirs(checks_directory));
    for (size_t i = 0; i < 3; i++) {
        const char *text = i == 2 ? one : none;
        assert(!f_path(path, sizeof(path), checks_directory, names[i]) && !f_write(path, text, strlen(text), true));
    }
    expect_pages(one, "pass");
    expect_pages("{\"total\":1,\"rows\":[{\"name\":", "unread");
    expect_pages("{\"total\":1}", "unread");
}
