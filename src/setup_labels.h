#ifndef HYDRA_SETUP_LABELS_H
#define HYDRA_SETUP_LABELS_H
/* The members of a remote setup plan in the order they are shown, with their
 * labels: for the CLI's review and the control centre's dialog. */
static const char *const plan_labels[][2] = {
    {"fingerprint", "Fingerprint"}, {"key_type", "Key type"}, {"host", "Host"}, {"known_hosts", "Will be added to"},
    {"repository", "Repository"}, {"branch", "Branch"}, {"commit", "Commit"}, {"path", "Path on the host"},
    {"method", "How"}, {"origin", "Origin"}, {"stays", "Stays here"}, {"notes", "Note"},
    {"platform", "Platform"}, {"hydra_version", "Hydra version"}, {"binary.trust", "Trust"},
    {"binary.source", "Binary source"}, {"binary.name", "Binary"}, {"binary.sha256", "Binary SHA-256"},
    {"package_sha256", "Package SHA-256"}, {"prefix", "Install location"}, {"changes", "Changes"}, {"agent", "Agent"},
    {"executable", "Executable"}, {"command", "Command"}, {"effect", "Runs"}, {"source", "Recipe"},
    {"docs_url", "Provider docs"}, {"verified_on", "Recipe checked"}, {"requires", "Requires"},
    {"expected_dirs", "Installs into"}, {"peer_fingerprint", "Host key"}, {"hashed", "Hashed entry"},
    {"change", "Change"}, {"record", "Setup record"}, {"remote", "On the remote"},
    {"remote_left", "Left on remote"}, {"local_left", "Left here"},
};
#endif
