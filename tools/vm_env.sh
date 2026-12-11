# Sourced by the tools/*_host.sh scripts. Every machine-specific value comes from the environment:
#   BG_VM_DIR   directory that holds (or will hold) the QEMU image        (required by image/boot)
#   BG_VM_PORT  host port forwarded to the guest's ssh                     (default 8022)
#   BG_KEY      ssh PRIVATE key; BG_KEY.pub is installed for root+qnxuser (default ~/.ssh/id_ed25519)
BG_REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BG_VM_PORT=${BG_VM_PORT:-8022}
BG_KEY=${BG_KEY:-$HOME/.ssh/id_ed25519}
BG_SSH_OPTS="-i $BG_KEY -o IdentitiesOnly=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=10"
bg_root() { ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS root@127.0.0.1 "$@"; }
bg_user() { ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS qnxuser@127.0.0.1 "$@"; }
# wait until the guest answers ssh (boot takes 20-40 s under KVM)
bg_wait_ssh() {
  local i
  for i in $(seq 1 60); do bg_root true 2>/dev/null && return 0; sleep 2; done
  echo "guest on port $BG_VM_PORT did not answer ssh" >&2; return 1
}
