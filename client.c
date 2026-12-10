#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <arpa/inet.h>

#define PORT "9000"

bool check_event(struct pollfd *pfds, int count, int sockfd) {
  for (int i = 0; i < 2; i++) {
    if ((pfds)[i].revents & POLLIN | (pfds)[i].revents & POLLHUP) {
      if ((pfds)[i].fd == 0) {
        // stdin
        // read from stdin
        char buff[100];
        if (fgets(buff, sizeof(buff), stdin) == NULL)
          return 0;
        // we wrote this message in our terminal
        // send
        int s;
        if ((s = send(sockfd, buff, strlen(buff), 0)) == -1) {
          perror("send");
          continue;
        }
        // else the message got sent
      } else if ((pfds)[i].fd == sockfd) {
        // we got a new message
        char buff[100];
        int r = recv(sockfd, buff, sizeof(buff) - 1, 0);
        if (r == 0) {
          printf("connection closed\n");
          return 0;
        }
        if (r == -1) {
          perror("recv");
          return 0;
        }
        buff[r] = '\0';
        printf("Recieved : %s", buff);
      }
    }
  }
  return 1;
}

int main(int argc, char *argv[]) {
  struct addrinfo hints, *res, *p;

  memset(&hints, 0, sizeof(hints));

  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  // check if input is valid
  if (argc < 3 || argc > 4) {
    fprintf(
        stderr,
        "Provide a hostname,client name, and possibly password for admin \n");
    return 1;
  }

  // fill our linked list
  if (getaddrinfo(argv[1], PORT, &hints, &res) != 0) {
    fprintf(stderr, "issue with ip or port\n");
    return 1;
  }

  int sockfd; // socket fd
  // check all nodes and connect to first one possible
  for (p = res; p != NULL; p = p->ai_next) {

    // create a socket
    if ((sockfd = socket(p->ai_family, p->ai_socktype, p->ai_protocol)) == -1) {
      perror("socket");
      continue;
    }

    // try to connect with this socket to node
    if (connect(sockfd, p->ai_addr, p->ai_addrlen) == -1) {
      perror("connect");
      close(sockfd);
      continue;
    }
    break; // connection successful
  }

  if (p == NULL) {
    fprintf(stderr, "ran out of nodes\n");
    exit(1);
  }

  freeaddrinfo(res);
  struct pollfd pfds[2];
  pfds[0].fd = 0; // stdin
  pfds[0].events = POLLIN;

  pfds[1].fd = sockfd;
  pfds[1].events = POLLIN;
  // send message
  char name_buf[100];
  // guard against name length
  if (strlen(argv[2]) > 98) {
    fprintf(stderr, "Name is too long\n");
    return 1;
  }
  snprintf(name_buf, sizeof(name_buf), "%s\n", argv[2]);
  send(sockfd, name_buf, strlen(name_buf), 0);

  // send extra info, like admin
  char extra[100];
  if (strlen(argv[3]) > 98) {
    fprintf(stderr, "Info is too long\n");
    return 1;
  }
  snprintf(extra, sizeof(extra), "%s\n", argv[3]);
  send(sockfd, extra, strlen(extra), 0);

  while (1) {
    int pollnum;
    if ((pollnum = poll(pfds, 2, 5000)) == -1) {
      perror("poll");
      break;
    }
    if (!check_event(pfds, 2, sockfd))
      break;
  }

  close(sockfd);
  return 0;
}
