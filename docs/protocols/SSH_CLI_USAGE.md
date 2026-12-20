# SSH CLI Usage

`ssh_cli_demo` is a lightweight first-party SSH CLI binary built on top of `libs/ssh_cli`.

## Build

```bash
cmake -S . -B build
cmake --build build --target ssh_cli_demo
```

Binary path:

- `build/libs/ssh_cli/ssh_cli_demo`

## Non-interactive command

```bash
./build/libs/ssh_cli/ssh_cli_demo \
  --host 127.0.0.1 \
  --port 22 \
  --user demo \
  --key /path/to/id_ed25519 \
  --cmd "echo HELLO"
```

## Interactive shell

```bash
./build/libs/ssh_cli/ssh_cli_demo \
  --host 127.0.0.1 \
  --port 22 \
  --user demo \
  --key /path/to/id_ed25519 \
  --interactive \
  --timeout-ms 300 \
  --poll-ms 15
```

## Optional strict host key checking

```bash
./build/libs/ssh_cli/ssh_cli_demo \
  --host 127.0.0.1 \
  --port 22 \
  --user demo \
  --key /path/to/id_ed25519 \
  --known-hosts /path/to/known_hosts \
  --strict-host-key \
  --cmd "echo SECURE"
```

## Interactive read tuning

- `--timeout-ms`: per-read wait timeout in milliseconds
- `--poll-ms`: polling interval used while waiting for interactive output

Use larger values for high-latency remote links.

## Integration tests

`ssh_cli` tests are grouped with ctest labels:

- unit: `ssh_cli_stub`, `ssh_cli_loopback`
- integration/smoke: `ssh_cli_process_probe`, `ssh_cli_process_local`

Run all `ssh_cli` tests:

```bash
ctest --test-dir build -L ssh_cli --output-on-failure
```

Enable external process probe test:

- `YUAN_RUN_SSH_CLI_PROCESS_PROBE=1`
- `YUAN_SSH_PROBE_HOST`
- `YUAN_SSH_PROBE_PORT`
- `YUAN_SSH_PROBE_USER`
- `YUAN_SSH_PROBE_KEY`

Enable local bootstrap integration test:

- `YUAN_RUN_SSH_CLI_LOCAL=1`

## VS Code Remote-SSH quick checklist (manual)

1. Ensure the release server enables publickey auth, interactive shell,
   SFTP, and `enable_port_forwarding`. VS Code starts a remote server with
   `exec` and reaches its loopback port through SSH forwarding.
2. Verify command probe works:

```bash
ssh -T -oBatchMode=yes -i /path/to/id_ed25519 user@host "echo VSCODE_PROBE_OK"
```

3. Verify interactive shell works:

```bash
ssh -tt -i /path/to/id_ed25519 user@host
```

4. Add the host to the OpenSSH config:

```sshconfig
Host yuan-linux-local
    HostName 192.168.96.128
    Port 22222
    User vscode-ssh
    IdentityFile ~/.ssh/id_rsa
    IdentitiesOnly yes
    PreferredAuthentications publickey
    PubkeyAuthentication yes
```

5. In VS Code, run `Remote-SSH: Connect to Host...`.
6. If the log reports `TCP port forwarding appears to be disabled`, set
   `enable_port_forwarding` to `true`, restart the server, and reconnect.
7. Confirm the bootstrap output contains `listeningOn==127.0.0.1:<port>==`.
