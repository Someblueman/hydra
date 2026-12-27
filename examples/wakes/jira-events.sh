#!/bin/sh
# The Jira issues that match a query, as events for hydra wake. An example of
# a check command: copy it and change what you need. Needs curl and jq.
#
#   jira-events.sh <site> <jql> [updates]
#   jira-events.sh https://example.atlassian.net 'project = APP AND statusCategory != Done'
#
# The query must narrow the search down and have no ORDER BY.
# With "updates" an issue is a new event after each change, otherwise only once.
#
# Sign-in: a file for curl that only you can read, ~/.config/hydra-jira.curl
# (or $JIRA_CURL_CONFIG), with an API token of your Atlassian account:
#   user = "you@example.com:API-TOKEN"

set -eu
site="${1:?the address of your Jira site}"
jql="${2:?a JQL query}"
updates="${3:-}"

answer="$(curl --fail --silent --show-error --max-time 60 \
    --config "${JIRA_CURL_CONFIG:-$HOME/.config/hydra-jira.curl}" \
    --get --data-urlencode "jql=$jql ORDER BY updated DESC" \
    --data 'maxResults=50&fields=summary,description,reporter,updated,status' \
    "$site/rest/api/2/search/jql")"

# Customers of a service desk are no members, so their issues wait for you.
printf '%s' "$answer" | jq -c --arg site "$site" --arg updates "$updates" '
    .issues[] | {
        id: (if $updates == "updates" then "\(.key)@\(.fields.updated)" else .key end),
        about: .key,
        title: "\(.key) (\(.fields.status.name)): \(.fields.summary)",
        url: "\($site)/browse/\(.key)",
        text: (.fields.description // ""),
        from: (if .fields.reporter.accountType == "atlassian" then "member" else "outsider" end)
    }'
