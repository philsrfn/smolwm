#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCKET_PATH "/tmp/smolwm.sock"

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <command> [args...]\n", argv[0]);
        return 1;
    }

    int sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("connect");
        close(sock);
        return 1;
    }

    // Build the command string
    char buf[1024];
    int pos = 0;
    for (int i = 1; i < argc; i++) {
        pos += snprintf(buf + pos, sizeof(buf) - pos, "%s%s", argv[i], (i < argc - 1) ? " " : "");
        if (pos >= (int)sizeof(buf) - 2) break;
    }
    buf[pos++] = '\n';
    buf[pos] = '\0';

    if (write(sock, buf, pos) < 0) {
        perror("write");
        close(sock);
        return 1;
    }

    // Read and print response
    char resp[1024];
    ssize_t n;
    while ((n = read(sock, resp, sizeof(resp) - 1)) > 0) {
        resp[n] = '\0';
        printf("%s", resp);
    }

    close(sock);
    return 0;
}
