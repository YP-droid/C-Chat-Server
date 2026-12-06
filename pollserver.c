#include <arpa/inet.h>
#include <asm-generic/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT "9000"
// waiting line size before kernel steps in and starts ignoring new
// connection requests
#define BACKLOG 10

// get client address
void *get_client_address(struct sockaddr *sa) {
  if (sa->sa_family == AF_INET)
    return &(((struct sockaddr_in *)sa)->sin_addr);

  return &(((struct sockaddr_in6 *)sa)->sin6_addr);
}

// delete a client fd
void del_from_pfds(struct pollfd **pfds, int *i, int *fdcount) {
  // bring the last fd to this position
  (*pfds)[*i] = (*pfds)[(*fdcount - 1)];
  (*fdcount)--;
  (*i)--; // i now holds a different client, so we need to process i again
}

// add a new fd
bool add_fd(int *fdcount, int *fdsize, int *newfd, struct pollfd **pfds) {
  if (*fdcount == *fdsize) {

    int newsize = *fdsize * 2;
    void *temp = realloc(*pfds, sizeof(**pfds) * newsize);
    if (!temp) {
      perror("pollfd size increase issue");
      return 0;
    }
    *fdsize = newsize; // double the size
    *pfds = temp;
  }
  // insert at end
  (*pfds)[*fdcount].fd = *newfd; // take input
  (*pfds)[*fdcount].events = POLLIN;
  (*pfds)[*fdcount].revents = 0;

  (*fdcount)++;
  return 1;
}

// new client for connection
void handle_new_client(int sockfd, int *fdcount, struct pollfd **pfds,
                       int *fdsize) {
  struct sockaddr_storage client_addr;
  socklen_t client_addr_len;
  char buff[INET6_ADDRSTRLEN];

  client_addr_len = sizeof(client_addr);

  int clientfd;

  if ((clientfd = accept(sockfd, (struct sockaddr *)&client_addr,
                         &client_addr_len)) == -1) {
    perror("New connection failed");
  } else {

    if (!add_fd(fdcount, fdsize, &clientfd, pfds)) {
      close(clientfd);
      return;
    }
    if (inet_ntop(client_addr.ss_family,
                  get_client_address((struct sockaddr *)&client_addr), buff,
                  sizeof(buff))) {
      printf("Got connection from : %s\n", buff);
    } else
      perror("inet_ntop");
  }
}

int sendall(int fd, const char *buf, int len) {
  int total = 0;
  while (total < len) {
    int n = send(fd, buf + total, len - total, MSG_NOSIGNAL);
    if (n == -1)
      return -1;
    total += n;
  }
  return 0;
}

// handle client data and hangup
void handle_client_data(int sockfd, int *fdcount, struct pollfd **pfds,
                        int *i) {
  char buff[256];
  int clientfd = (*pfds)[*i].fd;
  int bytes = recv(clientfd, buff, sizeof(buff) - 1, 0);

  if (bytes <= 0) {
    if (bytes == 0) {
      printf("client disconnected\n");
    } else {
      perror("recv");
    }
    del_from_pfds(pfds, i, fdcount);
    close(clientfd);
  } else {
    // we got data
    // read from buff
    buff[bytes] = '\0'; // null terminate the string
    printf("Client Send : %s\n", buff);

    // send to every other client
    for (int j = 0; j < *fdcount; j++) {
      int dest = (*pfds)[j].fd;
      if (dest == sockfd || dest == clientfd)
        continue;
      if (sendall(dest, buff, bytes) == -1)
        perror("send");
    }
  }
}

void check_events(int sockfd, int *fdcount, int *fdsize, struct pollfd **pfds) {

  for (int i = 0; i < *fdcount; i++) {

    if ((*pfds)[i].revents & (POLLIN | POLLHUP)) {
      if ((*pfds)[i].fd == sockfd) {
        handle_new_client(sockfd, fdcount, pfds, fdsize);
      } else {
        handle_client_data(sockfd, fdcount, pfds, &i);
      }
    }
  }
}

int main() {
  // create hints and build up linked list of available addresses for server
  // to use
  struct addrinfo hints, *res, *p;

  memset(&hints, 0, sizeof(hints));

  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  int gai;
  if ((gai = getaddrinfo("127.0.0.1", PORT, &hints, &res)) != 0) {
    fprintf(stderr, "gai error : %s\n", gai_strerror(gai));
    exit(1);
  }

  // loop through all addresses available to us based on preference using
  // hints
  int sockfd;
  int sockopt = 1;
  for (p = res; p != NULL; p = p->ai_next) {
    if ((sockfd = socket(p->ai_family, p->ai_socktype, p->ai_protocol)) == -1) {
      perror("socket");
      continue;
    }
    if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &sockopt, sizeof(int)) ==
        -1) {
      perror("socket options");
      close(sockfd);
      continue;
    }
    if (bind(sockfd, p->ai_addr, p->ai_addrlen) == -1) {
      perror("bind");
      close(sockfd);
      continue;
    }
    break;
  }

  freeaddrinfo(res);
  // if linked list got exhausted and we couldn't bind
  if (p == NULL) {
    fprintf(stderr, "server couldn't bind to an address\n");
    exit(1);
  }

  // mark sockfd as passive/listening
  if (listen(sockfd, BACKLOG) == -1) {
    perror("listen");
    close(sockfd);
    exit(1);
  }

  int clientfd;
  struct sockaddr_storage client_addr;

  int fdsize = 5;
  int fdcount = 1;
  struct pollfd *pollfds = malloc(sizeof(*pollfds) * fdsize);
  pollfds[0].fd = sockfd;
  pollfds[0].events = POLLIN;

  // store 10 client address at max, ipv4 or ipv6 does not matter, its big
  // enough to accommodate both
  char client_addr_stored[INET6_ADDRSTRLEN];
  printf("poll server waiting for connections...\n");

  // check for clients
  while (1) {
    int num_events = poll(pollfds, fdcount, 10000); // wait for 10 seconds
    if (num_events == -1) {
      perror("poll");
      continue;
    }
    if (num_events == 0) {
      printf("Timeout\n");
    }

    check_events(sockfd, &fdcount, &fdsize, &pollfds);
  }
  free(pollfds);
}
