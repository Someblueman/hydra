#!/bin/sh
# JSON helper unit cases sourced by test_json_output.sh

# =============================================================================
# Unit Tests for json_escape function
# =============================================================================

test_json_escape_plain_text() {
    echo ""
    echo "Testing json_escape with plain text..."

    result="$(json_escape "hello world")"
    assert_equal "hello world" "$result" "Plain text unchanged"
}

test_json_envelopes() {
    echo ""
    echo "Testing versioned JSON envelopes..."

    success="$(json_success fixture '{}')"
    assert_equal '{"schema_version":1,"ok":true,"command":"fixture","data":{}}' "$success" "Success envelope is stable JSON v1"

    failure="$(json_error fixture invalid_input 'bad input' 'retry safely')"
    assert_equal '{"schema_version":1,"ok":false,"command":"fixture","error":{"code":"invalid_input","message":"bad input","recovery":"retry safely"}}' "$failure" "Error envelope is stable JSON v1"
}

test_json_escape_double_quotes() {
    echo ""
    echo "Testing json_escape with double quotes..."

    result="$(json_escape 'hello "world"')"
    assert_equal 'hello \"world\"' "$result" "Double quotes escaped"
}

test_json_escape_backslashes() {
    echo ""
    echo "Testing json_escape with backslashes..."

    result="$(json_escape 'path\to\file')"
    assert_equal 'path\\to\\file' "$result" "Backslashes escaped"
}

test_json_escape_tabs() {
    echo ""
    echo "Testing json_escape with tabs..."

    # Create a string with a tab
    input="$(printf 'hello\tworld')"
    result="$(json_escape "$input")"
    assert_equal 'hello\tworld' "$result" "Tabs escaped"
}

test_json_escape_newlines() {
    echo ""
    echo "Testing json_escape with newlines..."

    # Create a string with a newline
    input="$(printf 'hello\nworld')"
    result="$(json_escape "$input")"

    # Newlines should be escaped as \n
    assert_equal 'hello\nworld' "$result" "Newlines escaped as \\n"
}

test_json_escape_cr_ff_bs() {
    echo ""
    echo "Testing json_escape with CR, FF, and backspace..."

    input="$(printf 'a\rb')"
    result="$(json_escape "$input")"
    assert_equal 'a\rb' "$result" "CR escaped as \\r"

    input="$(printf 'a\fb')"
    result="$(json_escape "$input")"
    assert_equal 'a\fb' "$result" "FF escaped as \\f"

    input="$(printf 'a\bb')"
    result="$(json_escape "$input")"
    assert_equal 'a\bb' "$result" "BS escaped as \\b"
}

test_json_escape_other_c0() {
    echo ""
    echo "Testing json_escape with other C0 bytes..."

    input="$(printf 'a\001b')"
    result="$(json_escape "$input")"
    assert_equal 'a\u0001b' "$result" "SOH escaped as \\u0001"

    input="$(printf 'a\037b')"
    result="$(json_escape "$input")"
    assert_equal 'a\u001fb' "$result" "US escaped as \\u001f"
}

test_json_escape_mixed_special() {
    echo ""
    echo "Testing json_escape with mixed special characters..."

    # String with quotes and backslashes
    result="$(json_escape 'say "hello\\there"')"
    assert_equal 'say \"hello\\\\there\"' "$result" "Mixed quotes and backslashes escaped"
}

test_json_escape_utf8() {
    echo ""
    echo "Testing json_escape preserves UTF-8 bytes..."

    # café: c3 a9 for é. Must round-trip even in a UTF-8 locale.
    input="$(printf 'caf\303\251')"
    result="$(LC_ALL=en_US.UTF-8 json_escape "$input")"
    assert_equal "$input" "$result" "UTF-8 payload bytes are not recoded"

    quoted="$(printf '"caf\303\251"')"
    result="$(LC_ALL=en_US.UTF-8 json_escape "$quoted")"
    expected="$(printf '\\"caf\303\251\\"')"
    assert_equal "$expected" "$result" "UTF-8 with quotes still escapes quotes only"
}

test_json_escape_keeps_literal_bytes() {
    echo ""
    echo "Testing json_escape leaves bytes that need no escaping alone..."

    # Literal shell metacharacters are input bytes here, not expansions.
    # shellcheck disable=SC2016
    for _jel_input in '' run_0123abcd 'attempt=1 class=success' 2026-11-14T01:02:03Z ' leading' 'trailing ' \
        - -n -e '%s%d' '$HOME' '`x`' "it's" '!x' '~x' '#x' '*' '?' '[a-z]' '[!a]' 'x;y' 'x|y' 'x&y' '(x)' '{x}' \
        '<x>' '^x' "$(printf 'caf\303\251')" "$(printf '\303')" "$(printf '\200\377')" "$(printf 'del\177x')"; do
        for _jel_locale in C C.UTF-8; do
            assert_equal "$_jel_input" "$(LC_ALL="$_jel_locale" json_escape "$_jel_input")" \
                "json_escape keeps '$_jel_input' in $_jel_locale"
        done
    done
}
