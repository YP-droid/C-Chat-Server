#include <arpa/inet.h>
#include <asm-generic/socket.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <threads.h>
#include <unistd.h>

#define PORT "9000"
#define BACKLOG 10

void sigchild_handler(int s) {
  (void)s;
  int saved_errno = errno;

  while (waitpid(-1, NULL, WNOHANG) > 0)
    ;
  errno = saved_errno;
}

void *get_in_addr(struct sockaddr *sa) {
  if (sa->sa_family == AF_INET)
    return &(((struct sockaddr_in *)sa)->sin_addr);
  return &(((struct sockaddr_in6 *)sa)->sin6_addr);
}

int main() {
  struct addrinfo hints, *res, *p;
  struct sigaction sa;
  struct sockaddr_storage client_addr;
  socklen_t client_addr_len;

  memset(&hints, 0, sizeof(hints));

  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;

  int rv;
  if ((rv = getaddrinfo(NULL, PORT, &hints, &res)) != 0) {
    fprintf(stderr, "get address info : %s\n", gai_strerror(rv));
    exit(1);
  }

  int sockfd;
  int sockoptint = 1;
  // check for a valid address to bind to
  for (p = res; p != NULL; p = p->ai_next) {
    if ((sockfd = socket(p->ai_family, p->ai_socktype, p->ai_protocol)) == -1) {
      perror("socket");
      continue;
    }

    if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &sockoptint,
                   sizeof(int)) == -1) {
      perror("socket opt");
      close(sockfd);
      continue;
    }

    if (bind(sockfd, p->ai_addr, p->ai_addrlen) == -1) {
      perror("bind");
      close(sockfd);
      continue;
    }

    // bind successful
    break;
  }

  freeaddrinfo(res);
  // if bind not successful, i.e. we run out of nodes in linked list and could
  // not bind
  if (p == NULL) {
    fprintf(stderr, "Could not bind\n");
    exit(1);
  }

  // listen to clients
  if (listen(sockfd, BACKLOG) == -1) {
    perror("listen");
    exit(1);
  }

  // reap child setup
  sa.sa_handler = sigchild_handler; // pointer to sigchild_handler
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;
  if (sigaction(SIGCHLD, &sa, NULL) == -1) {
    perror("sigaction");
    exit(1);
  }

  // now connect to client

  char store[INET6_ADDRSTRLEN];
  char msg[] = "Hello";
  char recieve[10];

  printf("server waiting for connection\n");
  while (1) {
    client_addr_len = sizeof(client_addr);
    int client_fd;
    if ((client_fd = accept(sockfd, (struct sockaddr *)&client_addr,
                            &client_addr_len)) == -1) {
      perror("accept");
      continue;
    }
    if (inet_ntop(client_addr.ss_family,
                  get_in_addr((struct sockaddr *)&client_addr), store,
                  sizeof(store)) == NULL) {
      close(client_fd);
      continue;
    }

    printf("Server got connection from : %s\n", store);

    if (!fork()) {
      close(sockfd);
      if (send(client_fd, &msg, strlen(msg), 0) == -1) {
        perror("send");
        close(client_fd);
        exit(1);
      }
      int rec = recv(client_fd, &recieve, sizeof(recieve) - 1, 0);
      if (rec == -1) {
        perror("recieve");
        close(client_fd);
        exit(1);
      }
      if (rec == 0) {
        printf("No connection");
        exit(1);
      }
      recieve[rec] = '\0';
      printf("%s\n", recieve);

      close(client_fd);
      exit(0);
    }
    close(client_fd);
  }
}
