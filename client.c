#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define PORT "9000"

// send exactly len bytes, retrying on short writes and EINTR
static int sendall(int fd, const char *buf, size_t len) {
  size_t total = 0;
  while (total < len) {
    ssize_t n = send(fd, buf + total, len - total, MSG_NOSIGNAL);
    if (n == -1) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    total += (size_t)n;
  }
  return 0;
}

// print complete newline-terminated messages, keeping any partial tail in
// inbuf/inlen for the next recv; the server already formats chat lines
static void print_messages(char *inbuf, size_t *inlen) {
  char *nl;
  while ((nl = memchr(inbuf, '\n', *inlen)) != NULL) {
    size_t linelen = (size_t)(nl - inbuf);
    if (linelen > 0 && inbuf[linelen - 1] == '\r')
      linelen--;
    printf("%.*s\n", (int)linelen, inbuf);
    fflush(stdout);

    size_t consumed = (size_t)(nl - inbuf) + 1;
    memmove(inbuf, inbuf + consumed, *inlen - consumed);
    *inlen -= consumed;
  }
}

// returns 1 to keep going, 0 to disconnect
static int check_event(struct pollfd *pfds, int sockfd, const char *name,
                       char *inbuf, size_t *inlen) {
  // stdin is readable (or closed with data still buffered): send one line
  if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
    char line[256];
    if (fgets(line, sizeof(line), stdin) == NULL)
      return 0; // EOF on stdin (POLLHUP without POLLIN can still leave data)

    size_t len = strlen(line);
    if (len > 0 && line[len - 1] != '\n') {
      // line longer than our buffer: drain the rest so it is not split
      int ch;
      while ((ch = getchar()) != '\n' && ch != EOF)
        ;
      fprintf(stderr, "message too long; not sent\n");
      return 1;
    }

    if (sendall(sockfd, line, len) == -1) {
      perror("send");
      return 0;
    }
    // the server does not echo chat to the sender; display it locally
    // admin commands are only logged on the server, so skip those here
    line[len - 1] = '\0'; // drop the newline
    size_t msglen = len - 1;
    if (msglen > 0 && line[msglen - 1] == '\r')
      line[--msglen] = '\0';
    if (strchr(line, '(') == NULL) {
      printf("%s: %s\n", name, line);
      fflush(stdout);
    }
  }

  // socket is readable: the server may send a whole message, part of one,
  // or several at once, so buffer bytes until a complete line arrives
  if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
    // reserve one byte for the terminating NUL
    size_t space = sizeof(inbuf) - 1 - *inlen;
    if (space > 0) {
      ssize_t r = recv(sockfd, inbuf + *inlen, space, 0);
      if (r == 0) {
        printf("\nconnection closed\n");
        return 0;
      }
      if (r == -1) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
          return 1;
        perror("recv");
        return 0;
      }
      *inlen += (size_t)r;
      print_messages(inbuf, inlen);
    }
    if (pfds[1].revents & (POLLHUP | POLLERR)) {
      printf("\nconnection closed\n");
      return 0;
    }
  }

  return 1;
}

int main(int argc, char *argv[]) {
  if (argc < 3 || argc > 4) {
    fprintf(stderr, "usage: %s <host> <name> [admin-password]\n", argv[0]);
    return 1;
  }

  const char *host = argv[1];
  const char *name = argv[2];
  const char *password = (argc == 4) ? argv[3] : "";

  if (strlen(name) > 200 || strchr(name, '\n') != NULL) {
    fprintf(stderr, "invalid name\n");
    return 1;
  }

  struct addrinfo hints, *res, *p;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  int rv;
  if ((rv = getaddrinfo(host, PORT, &hints, &res)) != 0) {
    fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(rv));
    return 1;
  }

  int sockfd = -1;
  for (p = res; p != NULL; p = p->ai_next) {
    if ((sockfd = socket(p->ai_family, p->ai_socktype, p->ai_protocol)) == -1) {
      perror("socket");
      continue;
    }
    if (connect(sockfd, p->ai_addr, p->ai_addrlen) == -1) {
      perror("connect");
      close(sockfd);
      sockfd = -1;
      continue;
    }
    break; // connected
  }
  freeaddrinfo(res);

  if (sockfd == -1) {
    fprintf(stderr, "could not connect to %s:%s\n", host, PORT);
    return 1;
  }

  // handshake: name line, then password line (empty if not given)
  char line[256];
  int n = snprintf(line, sizeof(line), "%s\n", name);
  if (n < 0 || (size_t)n >= sizeof(line) ||
      sendall(sockfd, line, (size_t)n) == -1) {
    perror("send name");
    close(sockfd);
    return 1;
  }
  n = snprintf(line, sizeof(line), "%s\n", password);
  if (n < 0 || (size_t)n >= sizeof(line) ||
      sendall(sockfd, line, (size_t)n) == -1) {
    perror("send password");
    close(sockfd);
    return 1;
  }

  struct pollfd pfds[2];
  pfds[0].fd = 0; // stdin
  pfds[0].events = POLLIN;
  pfds[0].revents = 0;

  pfds[1].fd = sockfd;
  pfds[1].events = POLLIN;
  pfds[1].revents = 0;

  // incomplete server messages are buffered across recv calls
  char inbuf[1024] = {0};
  size_t inlen = 0;

  while (1) {
    if (poll(pfds, 2, -1) == -1) {
      if (errno == EINTR)
        continue;
      perror("poll");
      break;
    }
    if (!check_event(pfds, sockfd, name, inbuf, &inlen))
      break;
  }

  close(sockfd);
  return 0;
}
