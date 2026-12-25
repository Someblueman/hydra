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
