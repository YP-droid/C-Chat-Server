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

#define PASSWORD "admin" // password a client must provide to become an admin
#define PORT "9000"
// waiting line size before kernel steps in and starts ignoring new
// connection requests
#define BACKLOG 10

char **banned; // store names of banned clients
char **muted;  // store names of muted clients

int banned_count = 0;
int banned_capacity = 10;

int muted_count = 0;
int muted_capacity = 10;

struct clientarr {
  char name[256];
  bool named;
  bool admin;
  char inbuf[256];
  int inlen; // must start at 0
  int state; // must start at 0
};
// get client address
void *get_client_address(struct sockaddr *sa) {
  if (sa->sa_family == AF_INET)
    return &(((struct sockaddr_in *)sa)->sin_addr);

  return &(((struct sockaddr_in6 *)sa)->sin6_addr);
}
// delete a client fd
void del_from_pfds(struct pollfd **pfds, struct clientarr **client_array,
                   int *i, int *fdcount) {
  // bring the last fd to this position
  (*pfds)[*i] = (*pfds)[(*fdcount - 1)];
  (*client_array)[*i] = (*client_array)[*fdcount - 1];
  (*fdcount)--;
  (*i)--; // i now holds a different client, so we need to process i again
}

void mute(int caller_fd, int target_fd, struct clientarr **clientarray,
          struct pollfd **pfds, int *fdcount, char *target_name) {

  if (!(*clientarray)[caller_fd].admin) {
    printf("Only admins can mute\n");
    return;
  }

  // if already banned
  for (int i = 0; i < muted_count; i++) {
    if (strcmp(muted[i], target_name) == 0) {
      printf("%s is already muted\n", target_name);
      return;
    }
  }
  char *t_name = strdup(target_name);
  if (!t_name) {
    perror("strdup");
    return;
  }

  // not already muted
  if (muted_count >= muted_capacity) {
    int new_capacity = 2 * muted_capacity;
    char **temp = realloc(muted, new_capacity * sizeof(*temp));
    if (!temp) {
      perror("Could not realloc muted list\n");
      return;
    }
    muted = temp;
    for (int i = muted_count; i < new_capacity; i++) {
      muted[i] = NULL;
    }
    muted[muted_count] = t_name;
    muted_capacity = new_capacity;
  }

  else {
    muted[muted_count] = target_name;
  }

  muted_count++;
  printf("****%s was muted****\n", target_name);
}

void ban(int caller_fd, int target_fd, struct clientarr **clientarray,
         struct pollfd **pfds, int *fdcount) {
  if (!(*clientarray)[caller_fd].admin) {
    printf("Only admin can ban\n");
    return;
  }

  char *target_name = (*clientarray)[target_fd].name;

  // check if already in banned
  for (int i = 0; i < banned_capacity; i++) {
    {
      if (banned[i] == NULL)
        continue;
      if (strcmp(banned[i], target_name) == 0) {
        printf("Already Banned");
        return;
      }
    }
  }

  // banned is full
  if (banned_count >= banned_capacity) {
    int new_capacity = 2 * banned_capacity;
    char **temp = realloc(banned, new_capacity * sizeof(*temp));
    if (!temp) {
      perror("Could not reallocate banned list\n");
      return;
    }
    for (int i = banned_capacity; i < new_capacity; i++) {
      temp[i] = NULL;
    }
    banned_capacity = new_capacity;
    banned = temp; // now twice as big
  }

  char *copy = strdup(target_name);
  if (!copy) {
    perror("strdup");
    return;
  }
  banned[banned_count] = copy;
  banned_count++;
  printf("****%s**** got banned\n", target_name);
  del_from_pfds(pfds, clientarray, &target_fd, fdcount);
}

void unban(int caller_fd, int target_fd, struct clientarr **clientarray,
           struct pollfd **pfds, int *fdcount, char *target_name) {
  if (!(*clientarray)[caller_fd].admin) {
    printf("Only admin can unban\n");
    return;
  }
  // check in banned list
  for (int i = 0; i < banned_count; i++) {
    if (banned[i] == NULL)
      continue;
    if (strcmp(banned[i], target_name) == 0) {
      printf("****%s was unbanned\n", banned[i]);
      free(banned[i]);
      if (i != banned_count - 1) {
        banned[i] = banned[banned_count - 1];
      }
      banned[banned_count - 1] = NULL;
      banned_count--;
      return;
    }
  }

  printf("%s is not banned\n", target_name);
}

// kick a client out
void kick(int caller_fd, int target_fd, struct clientarr **clientarray,
          struct pollfd **pfds, int *fdcount) {
  if (!(*clientarray)[caller_fd].admin) {
    printf("Only Admins can kick other members\n");
    return;
  }
  char got_kicked[256];
  strncpy(got_kicked, (*clientarray)[target_fd].name, sizeof(got_kicked) - 1);
  got_kicked[sizeof(got_kicked) - 1] = '\0';
  del_from_pfds(pfds, clientarray, &target_fd, fdcount);
  printf("****%s got kicked out****\n", got_kicked);
}

// add a new fd
bool add_fd(int *fdcount, int *fdsize, int *newfd, struct pollfd **pfds,
            struct clientarr **client_array) {
  if (*fdcount == *fdsize) {
    int newsize = *fdsize * 2;
    void *temp = realloc(*pfds, sizeof(**pfds) * newsize);
    if (!temp) {
      perror("pollfd size increase issue");
      return 0;
    }
    *pfds = temp;
    void *ctemp = realloc(*client_array, sizeof(**client_array) * newsize);
    if (!ctemp) {
      perror("pollfd size increase issue");
      return 0;
    }

    *client_array = ctemp;

    *fdsize = newsize; // double the size
  }
  // insert at end
  (*client_array)[*fdcount].named = false;
  (*client_array)[*fdcount].name[0] = '\0';
  (*pfds)[*fdcount].fd = *newfd;
  (*pfds)[*fdcount].events = POLLIN;
  (*pfds)[*fdcount].revents = 0;

  (*fdcount)++;
  return 1;
}

// new client for connection
void handle_new_client(int sockfd, int *fdcount, struct pollfd **pfds,
                       struct clientarr **client_array, int *fdsize) {
  struct sockaddr_storage client_addr;
  socklen_t client_addr_len;
  char buff[INET6_ADDRSTRLEN];

  client_addr_len = sizeof(client_addr);

  int clientfd;

  if ((clientfd = accept(sockfd, (struct sockaddr *)&client_addr,
                         &client_addr_len)) == -1) {
    perror("New connection failed");
  } else {

    if (!add_fd(fdcount, fdsize, &clientfd, pfds, client_array)) {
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
void handle_client_data(int sockfd, int *fdcount, struct pollfd **pfds,
                        struct clientarr **client_array, int *i) {
  int clientfd = (*pfds)[*i].fd;
  struct clientarr *c = &(*client_array)[*i];

  // intlen = valid bytes in inbuf
  //  free bytes left in inbuf; the -1 keeps room for a '\0'
  int space = sizeof(c->inbuf) - 1 - c->inlen;
  if (space <= 0) {
    printf("%s sent too much without newline\n", c->name);
    // remove client from pfds and client_array
    del_from_pfds(pfds, client_array, i, fdcount);
    close(clientfd);
    return;
  }

  // exactly ONE recv per poll event
  // append new bytes AFTER the leftover bytes, never more than `space`
  int bytes = recv(clientfd, c->inbuf + c->inlen, space, 0);
  if (bytes <= 0) {
    if (bytes == 0)
      printf("%s disconnected\n", c->name);
    else
      perror("recv");

    del_from_pfds(pfds, client_array, i, fdcount);
    close(clientfd);
    return;
  }
  c->inlen += bytes; // inbuf now holds `inlen` valid bytes

  // process every complete line currently in the buffer
  char *nl; // will point at the '\n' character
  // memchr searches only the first inlen bytes (the valid ones) for '\n'
  // loop continues as long as at least one complete line exists
  while ((nl = memchr(c->inbuf, '\n', c->inlen)) != NULL) {
    int linelen = nl - c->inbuf; // number of chars before the '\n'
    c->inbuf[linelen] =
        '\0'; // overwrite '\n' with '\0' so the line is a C string
    if (linelen > 0 &&
        c->inbuf[linelen - 1] ==
            '\r') // if user is on windows or uses protocol like
                  // http,telnet,the line is ended with \r\n instead of \n
      c->inbuf[linelen - 1] =
          '\0'; // strip '\r' if client sent "\r\n" (telnet, Windows)

    if (c->state == 0) { // state 0: this line is the client's name
      // copy at most sizeof(name)-1 chars so we can't overflow name
      strncpy(c->name, c->inbuf, sizeof(c->name) - 1);
      c->name[sizeof(c->name) - 1] =
          '\0';        // strncpy may not terminate, so force it
      c->named = true; // client can now receive broadcasts
      c->state = 1;    // next line will be the admin line
    } else if (c->state ==
               1) { // state 1: this line is the admin password (or empty)
      if (strcmp(c->inbuf, PASSWORD) == 0) // exact match with the password
        c->admin = true;                   // grant admin
      c->state = 2;                        // done with setup, now chatting
    } else { // state 2: normal chat message, broadcast it
      printf("%s Sent : %s\n", c->name, c->inbuf); // log on the server
      char msg[600];                               // outgoing message buffer
      // build "name: message\n" (snprintf won't overflow msg)
      snprintf(msg, sizeof(msg), "%s: %s\n", c->name, c->inbuf);
      int len = strlen(msg); // number of bytes to send

      // send to everyone else
      for (int j = 0; j < *fdcount; j++) {
        if (!(*client_array)[j].named)
          continue;
        int dest = (*pfds)[j].fd;
        if (dest == sockfd || dest == clientfd)
          continue;
        if (sendall(dest, msg, len) == -1)
          perror("send");
      }
    }

    // remove the consumed line (text + '\n') from the front of the buffer
    int consumed = linelen + 1; // +1 for the '\n'
    // shift the remaining bytes (start of next line, if any) to the front
    memmove(c->inbuf, c->inbuf + consumed, c->inlen - consumed);
    c->inlen -= consumed; // buffer now holds fewer valid bytes
  } // loop again: the buffer might hold another complete line
  // if no '\n' is left, we just return and wait for the next poll event
}

void check_events(int sockfd, int *fdcount, int *fdsize, struct pollfd **pfds,
                  struct clientarr **client_array) {

  for (int i = 0; i < *fdcount; i++) {

    if ((*pfds)[i].revents & (POLLIN | POLLHUP)) {
      if ((*pfds)[i].fd == sockfd) {
        handle_new_client(sockfd, fdcount, pfds, client_array, fdsize);
      } else {
        handle_client_data(sockfd, fdcount, pfds, client_array, &i);
      }
    }
  }
}

int main() {
  // create hints and build up linked list of available addresses for server
  // to use
  banned =
      malloc(10 * sizeof(*banned)); // initially can hold 9 banned client names

  muted = malloc(10 * sizeof(*muted));

  for (int i = 0; i < 10; i++) {
    banned[i] = NULL;
  }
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
  struct clientarr *client_array = calloc(fdsize, sizeof(*client_array));
  struct pollfd *pollfds = malloc(sizeof(*pollfds) * fdsize);
  pollfds[0].fd = sockfd;
  pollfds[0].events = POLLIN;

  char client_addr_stored[INET6_ADDRSTRLEN];
  printf("poll server waiting for connections...\n");

  // check for clients
  while (1) {
    int num_events = poll(pollfds, fdcount, -1); // wait forever
    if (num_events == -1) {
      perror("poll");
      continue;
    }
    if (num_events == 0) {
      printf("Timeout\n");
    }

    check_events(sockfd, &fdcount, &fdsize, &pollfds, &client_array);
  }
  free(pollfds);
}
