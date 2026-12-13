#include <arpa/inet.h>
#include <asm-generic/socket.h>
#include <math.h>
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

// find a client's slot by name; returns -1 if not found
int find_client(struct clientarr **client_array, int fdcount,
                const char *name) {
  for (int j = 0; j < fdcount; j++) {
    if ((*client_array)[j].named && strcmp((*client_array)[j].name, name) == 0)
      return j;
  }
  return -1;
}

// all commands below are admin-only; prints a message and returns 0 otherwise
int require_admin(struct clientarr **client_array, int caller_idx,
                  const char *what) {
  if (!(*client_array)[caller_idx].admin) {
    printf("Only admins can %s\n", what);
    return 0;
  }
  return 1;
}

// remove the client in slot idx from pollfds/client_array and close its socket
void remove_client(struct pollfd **pfds, struct clientarr **client_array,
                   int *fdcount, int idx) {
  int fd = (*pfds)[idx].fd;
  del_from_pfds(pfds, client_array, &idx, fdcount);
  close(fd);
}

// banned/muted
int list_contains(char **list, int count, const char *name) {
  for (int i = 0; i < count; i++) {
    if (list[i] != NULL && strcmp(list[i], name) == 0)
      return 1;
  }
  return 0;
}

int list_add(char ***list, int *count, int *capacity, const char *name) {
  if (*count >= *capacity) {
    int new_capacity = *capacity * 2;
    char **temp = realloc(*list, new_capacity * sizeof(**list));
    if (!temp) {
      perror("realloc");
      return -1;
    }
    for (int i = *capacity; i < new_capacity; i++)
      temp[i] = NULL;
    *list = temp;
    *capacity = new_capacity;
  }

  char *copy = strdup(name);
  if (!copy) {
    perror("strdup");
    return -1;
  }
  (*list)[*count] = copy;
  (*count)++;
  return 0;
}

int list_remove(char **list, int *count, const char *name) {
  for (int i = 0; i < *count; i++) {
    if (list[i] != NULL && strcmp(list[i], name) == 0) {
      free(list[i]);
      list[i] = list[*count - 1];
      list[*count - 1] = NULL;
      (*count)--;
      return 1;
    }
  }
  return 0;
}

// mute: stop the target's messages from being broadcast (stays connected)
int mute(struct clientarr **client_array, int caller_idx, int target_idx) {
  if (!require_admin(client_array, caller_idx, "mute"))
    return -1;
  if (target_idx < 0 || !(*client_array)[target_idx].named) {
    printf("No such user\n");
    return -1;
  }

  const char *name = (*client_array)[target_idx].name;
  if (list_contains(muted, muted_count, name)) {
    printf("%s is already muted\n", name);
    return -1;
  }
  if (list_add(&muted, &muted_count, &muted_capacity, name) != 0)
    return -1;

  printf("%s was muted\n", name);
  return 0;
}

// unmute: lift a mute (target does not need to be connected)
int unmute(struct clientarr **client_array, int caller_idx,
           const char *target_name) {
  if (!require_admin(client_array, caller_idx, "unmute"))
    return -1;
  if (!list_remove(muted, &muted_count, target_name)) {
    printf("%s is not muted\n", target_name);
    return -1;
  }
  printf("%s was unmuted\n", target_name);
  return 0;
}

// ban: disconnect the target and stop the name from rejoining
int ban(struct pollfd **pfds, struct clientarr **client_array, int *fdcount,
        int caller_idx, int target_idx) {
  if (!require_admin(client_array, caller_idx, "ban"))
    return -1;
  if (target_idx < 0 || !(*client_array)[target_idx].named) {
    printf("No such user\n");
    return -1;
  }
  if (target_idx == caller_idx) {
    printf("You cannot ban yourself\n");
    return -1;
  }

  char name[sizeof((*client_array)[0].name)];
  snprintf(name, sizeof(name), "%s", (*client_array)[target_idx].name);

  if (list_contains(banned, banned_count, name)) {
    printf("%s is already banned\n", name);
    return -1;
  }
  if (list_add(&banned, &banned_count, &banned_capacity, name) != 0)
    return -1;

  remove_client(pfds, client_array, fdcount, target_idx);
  printf("%s got banned\n", name);
  return 0;
}

// unban: lift a ban (target does not need to be connected)
int unban(struct clientarr **client_array, int caller_idx,
          const char *target_name) {
  if (!require_admin(client_array, caller_idx, "unban"))
    return -1;
  if (!list_remove(banned, &banned_count, target_name)) {
    printf("%s is not banned\n", target_name);
    return -1;
  }
  printf("%s was unbanned\n", target_name);
  return 0;
}

// kick: disconnect the target
int kick(struct pollfd **pfds, struct clientarr **client_array, int *fdcount,
         int caller_idx, int target_idx) {
  if (!require_admin(client_array, caller_idx, "kick"))
    return -1;
  if (target_idx < 0 || !(*client_array)[target_idx].named) {
    printf("No such user\n");
    return -1;
  }
  if (target_idx == caller_idx) {
    printf("You cannot kick yourself\n");
    return -1;
  }

  char name[sizeof((*client_array)[0].name)];
  snprintf(name, sizeof(name), "%s", (*client_array)[target_idx].name);

  remove_client(pfds, client_array, fdcount, target_idx);
  printf("%s was kicked\n", name);
  return 0;
}

// if line is "cmd(arg)", copy arg into out and return 1, else return 0
int parse_cmd(const char *line, const char *cmd, char *out, size_t out_size) {
  size_t cmd_len = strlen(cmd);
  if (strncmp(line, cmd, cmd_len) != 0 || line[cmd_len] != '(')
    return 0;

  const char *start = line + cmd_len + 1;
  const char *end = strchr(start, ')');
  if (end == NULL)
    return 0;

  size_t len = end - start;
  if (len >= out_size)
    return 0;

  memcpy(out, start, len);
  out[len] = '\0';
  return 1;
}

// dispatch one command line; returns 1 if the line was a command.
// *deleted is set when a client may have been removed so the caller can
// re-find its own slot afterwards.
int handle_command(struct pollfd **pfds, struct clientarr **client_array,
                   int *fdcount, int caller_idx, const char *line,
                   int *deleted) {
  char target[256];

  if (parse_cmd(line, "kick", target, sizeof(target))) {
    kick(pfds, client_array, fdcount, caller_idx,
         find_client(client_array, *fdcount, target));
    *deleted = 1;
    return 1;
  }
  if (parse_cmd(line, "ban", target, sizeof(target))) {
    ban(pfds, client_array, fdcount, caller_idx,
        find_client(client_array, *fdcount, target));
    *deleted = 1;
    return 1;
  }
  if (parse_cmd(line, "unban", target, sizeof(target))) {
    unban(client_array, caller_idx, target);
    return 1;
  }
  if (parse_cmd(line, "mute", target, sizeof(target))) {
    mute(client_array, caller_idx, find_client(client_array, *fdcount, target));
    return 1;
  }
  if (parse_cmd(line, "unmute", target, sizeof(target))) {
    unmute(client_array, caller_idx, target);
    return 1;
  }
  return 0;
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
  // insert at end, fully zeroed so inlen/state/admin start clean
  memset(&(*client_array)[*fdcount], 0, sizeof((*client_array)[*fdcount]));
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
      printf("%s joined\n", (*client_array)[*fdcount - 1].name);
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
  // keep our own slot index: removing another client can move it
  int idx = *i;
  int clientfd = (*pfds)[idx].fd;
  struct clientarr *c = &(*client_array)[idx];

  // c->inlen = valid bytes in inbuf
  // space = free bytes left in inbuf; the -1 keeps room for a '\0'
  int space = sizeof(c->inbuf) - 1 - c->inlen;
  if (space <= 0) {
    printf("%s sent too much without newline\n", c->name);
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

  char *nl;
  // process every complete line currently in the buffer
  while ((nl = memchr(c->inbuf, '\n', c->inlen)) != NULL) {
    int linelen = nl - c->inbuf; // number of chars before the '\n'
    c->inbuf[linelen] = '\0';    // make the line a C string
    if (linelen > 0 && c->inbuf[linelen - 1] == '\r')
      c->inbuf[linelen - 1] = '\0'; // strip '\r' from "\r\n"

    if (c->state == 0) { // state 0: this line is the client's name
      strncpy(c->name, c->inbuf, sizeof(c->name) - 1);
      c->name[sizeof(c->name) - 1] = '\0';

      if (list_contains(banned, banned_count, c->name)) {
        printf("%s tried to join but is banned\n", c->name);
        del_from_pfds(pfds, client_array, i, fdcount);
        close(clientfd);
        return;
      }

      c->named = true;
      c->state = 1;
    } else if (c->state ==
               1) { // state 1: this line is the admin password (or empty)
      if (strcmp(c->inbuf, PASSWORD) == 0)
        c->admin = true;
      c->state = 2;
    } else { // state 2: chat message or admin command
      printf("%s Sent : %s\n", c->name, c->inbuf);

      if (list_contains(muted, muted_count, c->name)) {
        const char *notice = "You are muted\n";
        sendall(clientfd, notice, strlen(notice));
      } else {
        int deleted = 0;
        int is_command = handle_command(pfds, client_array, fdcount, idx,
                                        c->inbuf, &deleted);

        if (deleted) {
          // removing a client may have moved our own slot; re-find it
          int found = -1;
          for (int j = 0; j < *fdcount; j++) {
            if ((*pfds)[j].fd == clientfd) {
              found = j;
              break;
            }
          }
          if (found < 0)
            return; // we were removed ourselves
          idx = found;
          c = &(*client_array)[found];
        }

        if (!is_command) {
          char msg[600];
          // build "name: message\n" (snprintf won't overflow msg)
          int len = snprintf(msg, sizeof(msg), "%s: %s\n", c->name, c->inbuf);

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
      }
    }

    // drop the consumed line (text + '\n') and keep the rest
    int consumed = linelen + 1;
    memmove(c->inbuf, c->inbuf + consumed, c->inlen - consumed);
    c->inlen -= consumed;
  }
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
    muted[i] = NULL;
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
