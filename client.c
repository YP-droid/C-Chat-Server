#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <arpa/inet.h>

#define PORT "9000"

int main(int argc, char *argv[]) {
  struct addrinfo hints, *res, *p;

  memset(&hints, 0, sizeof(hints));

  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;

  // check if input is valid
  if (argc != 2) {
    fprintf(stderr, "Need a hostname \n");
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

  // recieve message
  char x[10];
  int rn = recv(sockfd, &x, sizeof(x), 0);
  if (rn > 0) {
    x[rn] = '\0';
    printf("%s\n", x);
  }

  // send message
  char y[] = "Yash\n";
  send(sockfd, y, strlen(y), 0);
  freeaddrinfo(res);
  return 0;
}
