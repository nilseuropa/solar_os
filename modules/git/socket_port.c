#include "git2_util.h"
#include "streams/socket.h"

/* libgit2's HTTP parser uses our registered, certificate-verified TLS
 * stream. Git remotes use the existing SolarOS SSH exec service. */
int git_socket_stream__connect_timeout;
int git_socket_stream__timeout;

int git_socket_stream_global_init(void) { return 0; }

int git_socket_stream_new(git_stream **out, const char *host, const char *port)
{
    (void)out;
    (void)host;
    (void)port;
    git_error_set_str(GIT_ERROR_NET, "use an HTTPS or SSH remote");
    return -1;
}
