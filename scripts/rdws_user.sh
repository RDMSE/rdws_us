#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Rafael Dias
# SPDX-License-Identifier: AGPL-3.0-only
#
# Manages the gateway's users (table `users`) in a running Postgres container. There is no
# user-management API yet: this is the way to create the first users of an environment, change a
# password, or deactivate the seed `admin` (V1) before an environment is exposed.
#
#   scripts/rdws_user.sh list
#   scripts/rdws_user.sh create <username> <email> <admin|operator|viewer>   # asks for the password
#   scripts/rdws_user.sh passwd <username>                                   # asks for the password
#   scripts/rdws_user.sh activate <username>
#   scripts/rdws_user.sh deactivate <username>
#
# Environment: DB_CONTAINER (default rdws_postgres_qa; rdws_postgres_prod in production), DB_USER
# (default rdws_user), DB_NAME (default rdws_qa). With DOCKER_HOST=ssh://... it runs against a
# remote host, as deploy-prod.yml does.
#
# The password never goes on a command line (where `ps` and the shell history would show it): it
# is asked twice on a terminal, or read as one line from stdin otherwise, and reaches psql through
# its stdin. Hashed with pgcrypto's bcrypt (cost 12), as the V1 seed and the login query expect.
set -euo pipefail

DB_CONTAINER="${DB_CONTAINER:-rdws_postgres_qa}"
DB_USER="${DB_USER:-rdws_user}"
DB_NAME="${DB_NAME:-rdws_qa}"
MIN_PASSWORD_LENGTH=12

usage() {
  sed -n '9,13p' "$0" | sed 's/^# \{0,1\}//' >&2
  exit 2
}

# A value for psql's \set, between single quotes: backslash and quote escaped
psql_quote() {
  local v="${1//\\/\\\\}"
  printf "'%s'" "${v//\'/\'\'}"
}

# Runs the SQL read from stdin; psql variables were set at its top with \set
run_sql() {
  docker exec -i "$DB_CONTAINER" psql -X -v ON_ERROR_STOP=1 -U "$DB_USER" -d "$DB_NAME" "$@"
}

read_password() {
  local first second
  if [ -t 0 ]; then
    read -r -s -p "Password: " first && echo >&2
    read -r -s -p "Again: " second && echo >&2
    if [ "$first" != "$second" ]; then
      echo "the two passwords differ" >&2
      exit 1
    fi
  else
    IFS= read -r first || true
  fi
  if [ "${#first}" -lt "$MIN_PASSWORD_LENGTH" ]; then
    echo "password shorter than $MIN_PASSWORD_LENGTH characters" >&2
    exit 1
  fi
  PASSWORD="$first"
}

# Fails when the statement changed no row (unknown user)
expect_one_row() {
  local out
  out="$(cat)"
  if [ "$out" != "UPDATE 1" ] && [ "$out" != "INSERT 0 1" ]; then
    echo "no such user (or nothing changed): $out" >&2
    exit 1
  fi
  echo "$out"
}

[ $# -ge 1 ] || usage
command="$1"
shift

case "$command" in
  list)
    [ $# -eq 0 ] || usage
    run_sql -c "SELECT username, email, role, active, updated_at, updated_by FROM users ORDER BY id"
    ;;
  create)
    [ $# -eq 3 ] || usage
    case "$3" in admin | operator | viewer) ;; *) usage ;; esac
    read_password
    {
      printf '\\set username %s\n\\set email %s\n\\set role %s\n\\set pw %s\n' \
        "$(psql_quote "$1")" "$(psql_quote "$2")" "$(psql_quote "$3")" "$(psql_quote "$PASSWORD")"
      echo "INSERT INTO users (username, email, password_hash, role, updated_by)
            VALUES (:'username', :'email', crypt(:'pw', gen_salt('bf', 12)), :'role', 'rdws_user.sh');"
    } | run_sql | expect_one_row
    ;;
  passwd)
    [ $# -eq 1 ] || usage
    read_password
    {
      printf '\\set username %s\n\\set pw %s\n' "$(psql_quote "$1")" "$(psql_quote "$PASSWORD")"
      echo "UPDATE users SET password_hash = crypt(:'pw', gen_salt('bf', 12)),
                   updated_at = now(), updated_by = 'rdws_user.sh'
            WHERE username = :'username';"
    } | run_sql | expect_one_row
    ;;
  activate | deactivate)
    [ $# -eq 1 ] || usage
    active=$([ "$command" = activate ] && echo true || echo false)
    {
      printf '\\set username %s\n' "$(psql_quote "$1")"
      echo "UPDATE users SET active = $active, updated_at = now(), updated_by = 'rdws_user.sh'
            WHERE username = :'username';"
    } | run_sql | expect_one_row
    ;;
  *)
    usage
    ;;
esac
