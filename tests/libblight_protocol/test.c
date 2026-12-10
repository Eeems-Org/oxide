#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kcmp.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "test.h"

#define __RIGHT_HERE__                                                         \
  fprintf(stderr, "<============================ %s:%d\n", __FILE__, __LINE__)
#define UNUSED(x) (void)(x)
#define TRY(expression, c_expression, f_expression)                            \
  {                                                                            \
    jmp_buf __ex_buf__;                                                        \
    void __ex_handle__(int s) {                                                \
      UNUSED(s);                                                               \
      assert(signal(SIGABRT, SIG_DFL) != SIG_ERR);                             \
      longjmp(__ex_buf__, 1);                                                  \
    }                                                                          \
    assert(signal(SIGABRT, __ex_handle__) != SIG_ERR);                         \
    if (setjmp(__ex_buf__) == 0) {                                             \
      expression;                                                              \
    } else {                                                                   \
      c_expression;                                                            \
    }                                                                          \
    f_expression;                                                              \
  }
#define THROW longjmp(__ex_buf__, 1)

static int failed_tests = 0;
static int total_tests = 0;
static int skipped_tests = 0;
#define TEST_EXPR(name, expression, predicate)                                 \
  {                                                                            \
    total_tests++;                                                             \
    if (predicate) {                                                           \
      int __success__ = 0;                                                     \
      TRY(expression, __success__ = 1, {                                       \
        if (__success__ == 0) {                                                \
          fprintf(stderr, "PASS");                                             \
        } else {                                                               \
          fprintf(stderr, "FAIL");                                             \
        }                                                                      \
        fprintf(stderr, "   : " #name "()\n");                                 \
      });                                                                      \
      failed_tests += __success__;                                             \
    } else {                                                                   \
      skipped_tests++;                                                         \
      fprintf(stderr, "SKIP   : " #name "()\n");                               \
    }                                                                          \
  }
#define TEST(method, predicate) TEST_EXPR(method, method(), predicate)

static blight_bus* bus = NULL;

void
test_blight_header_from_data() {
  blight_header_t x;
  x.type = 1;
  x.ackid = 1;
  x.size = 1;
  blight_header_t header = blight_header_from_data((blight_data_t)&x);
  assert(header.type == 1);
  assert(header.ackid == 1);
  assert(header.size == 1);
  x.type = 0;
  x.ackid = 0;
  x.size = 0;
  blight_header_t header2 = blight_header_from_data((blight_data_t)&x);
  assert(header2.type == 0);
  assert(header2.ackid == 0);
  assert(header2.size == 0);
}
void
test_blight_message_from_data() {
  blight_header_t header;
  header.type = 1;
  header.ackid = 1;
  header.size = 1;
  blight_data_t data = malloc(sizeof(blight_header_t) + 1);
  assert(data != NULL && "Failed to malloc a header");
  memcpy(data, &header, sizeof(blight_header_t));
  data[sizeof(blight_header_t)] = 'a';
  blight_message_t* message = blight_message_from_data(data);
  assert(message != NULL);
  assert(message->header.type == 1);
  assert(message->header.ackid == 1);
  assert(message->header.size == 1);
  assert(message->data != NULL);
  assert(*message->data == 'a');
  blight_message_deref(message);
  free(data);
}
void
test_blight_message_from_socket_rejects_zero_data() {
  int fd = create_test_connection_fd();
  assert(fd > 0);

  for (int type = Repaint; type <= GhostControl; type++) {
    if (type == Ack || type == Ping || type == List || type == Focus) {
      continue;
    }

    blight_header_t hdr;
    hdr.type = type;
    hdr.ackid = 1;
    hdr.size = 0;
    assert(test_ring_socket_write(fd, &hdr, sizeof(hdr)) == sizeof(hdr));

    blight_message_t* msg = NULL;
    int res = blight_message_from_socket(fd, &msg);
    assert(res < 0);
    assert(errno == EBADMSG);
    assert(msg == NULL);
  }

  test_ring_socket_close(fd);
}
void
test_blight_dup_flags_independent() {
  int fd = create_test_connection_fd();
  assert(fd > 0);

  int flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert((flags & O_NONBLOCK) == 0);

  assert(fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);

  flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert((flags & O_NONBLOCK) != 0);

  int fd2 = blight_dup(fd);
  assert(fd2 >= 0);

  int flags2 = fcntl(fd2, F_GETFL);
  assert(flags2 >= 0);
  assert((flags2 & O_NONBLOCK) == 0);

  flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert((flags & O_NONBLOCK) != 0);

  close(fd2);
  test_ring_socket_close(fd);

  fd = create_test_connection_fd();
  assert(fd > 0);

  flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert((flags & O_NONBLOCK) == 0);

  fd2 = blight_dup(fd);
  assert(fd2 >= 0);

  flags2 = fcntl(fd2, F_GETFL);
  assert(flags2 >= 0);
  assert((flags2 & O_NONBLOCK) == 0);

  assert(fcntl(fd2, F_SETFL, flags2 | O_NONBLOCK) == 0);

  flags2 = fcntl(fd2, F_GETFL);
  assert(flags2 >= 0);
  assert((flags2 & O_NONBLOCK) != 0);

  flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert((flags & O_NONBLOCK) == 0);

  close(fd2);
  test_ring_socket_close(fd);
}
void
test_blight_fd_compare() {
  int fd = create_test_connection_fd();
  assert(fd > 0);

  int res = blight_fd_compare(fd, fd);
  assert(res == 0);

  int fd2 = dup(fd);
  assert(fd2 >= 0);

  res = blight_fd_compare(fd, fd2);
  assert(res == 0);

  close(fd2);

  fd2 = blight_dup(fd);
  assert(fd2 >= 0);

  res = blight_fd_compare(fd, fd2);
  assert(res == 0);

  close(fd2);
  test_ring_socket_close(fd);
}
void
test_blight_message_from_socket_nonblocking_returns_eagain() {
  int fd = create_test_connection_fd();
  assert(fd > 0);

  int flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert(fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);

  blight_message_t* msg = NULL;
  int res = blight_message_from_socket(fd, &msg);
  assert(res < 0);
  assert(errno == EAGAIN);
  assert(msg == NULL);

  test_ring_socket_close(fd);
}
void
short_sleep() {
  struct timespec args;
  args.tv_sec = 0;
  args.tv_nsec = 100;
  struct timespec res;
  nanosleep(&args, &res);
}
void
test_blight_message_from_socket_blocking_waits() {
  int fd = create_test_connection_fd();
  assert(fd > 0);

  int flags = fcntl(fd, F_GETFL);
  assert(flags >= 0);
  assert((flags & O_NONBLOCK) == 0);

  _Atomic bool ready = false;
  int res = -1;
  blight_message_t* msg = NULL;

  void* reader_fn(void*) {
    atomic_store(&ready, true);
    res = blight_message_from_socket(fd, &msg);
    return NULL;
  }

  pthread_t reader;
  assert(pthread_create(&reader, NULL, reader_fn, NULL) == 0);

  while (!atomic_load(&ready)) {
    short_sleep();
  }
  assert(res == -1);
  short_sleep();
  short_sleep();
  short_sleep();
  assert(res == -1);

  blight_header_t header = {.type = Ping, .ackid = 1, .size = 0};
  assert(test_ring_socket_write(fd, &header, sizeof(header)) == sizeof(header));
  pthread_join(reader, NULL);

  assert(res == 0);
  assert(msg != NULL);
  assert(msg->header.type == Ping);
  assert(msg->header.ackid == 1);
  blight_message_deref(msg);

  test_ring_socket_close(fd);
}
void
test_blight_message_from_data_rejects_zero_data() {
  for (int type = Repaint; type <= GhostControl; type++) {
    if (type == Ack || type == Ping || type == List || type == Focus) {
      continue;
    }

    blight_header_t hdr;
    hdr.type = type;
    hdr.ackid = 1;
    hdr.size = 0;
    blight_data_t buf = malloc(sizeof(hdr));
    assert(buf != NULL);
    memcpy(buf, &hdr, sizeof(hdr));
    blight_message_t* msg = blight_message_from_data(buf);
    assert(msg == NULL);
    free(buf);
  }
}
void
test_blight_bus_connect_system() {
  assert(blight_bus_connect_system(&bus) > 0);
  assert(bus != NULL);
}
void
test_blight_service_available() {
  assert(blight_service_available(bus));
}
int
test_blight_service_open() {
  int res = blight_service_open(bus);
  assert(res > 0);
  return res;
}
void
test_blight_service_input_open() {
  blight_input_buffer_t* buf = blight_service_input_open(bus, 0);
  assert(buf != NULL);
  assert(buf->device == 0);
  assert(buf->fd >= 0);
  assert(buf->ringBuffer != NULL);
  blight_input_buffer_deref(buf);
}
int
test_blight_message_from_socket(int fd) {
  blight_data_t response = NULL;
  int res = blight_send_message(fd, Ping, 1, 0, NULL, -1, &response);
  assert(res == 0);
  assert(response == NULL);
  int pingid = 0;
  blight_message_t* message = NULL;
  res = -EAGAIN;
  while (-res == EAGAIN || -res == EINTR || (res == 0 && pingid == 0)) {
    res = blight_message_from_socket(fd, &message);
    if (res == 0 && message != NULL) {
      if (message->header.type == Ack && message->header.ackid == 1) {
        pingid = message->header.ackid;
        blight_message_deref(message);
        break;
      }
      blight_message_deref(message);
    }
  }
  assert(res == 0);
  assert(pingid == 1);
  return pingid;
}
int
test_blight_send_message(int fd, int pingid) {
  blight_data_t response = NULL;
  int res = blight_send_message(fd, Ack, pingid, 0, NULL, 0, &response);
  assert(res == 0);
  assert(response == NULL);
  res = blight_send_message(fd, Ping, 1, 0, NULL, -1, &response);
  assert(res == 0);
  assert(response == NULL);
  blight_message_t* message = NULL;
  int got_ack = 0;
  res = -EAGAIN;
  while (-res == EAGAIN || -res == EINTR || (res == 0 && !got_ack)) {
    res = blight_message_from_socket(fd, &message);
    if (res == 0 && message != NULL) {
      if (message->header.type == Ack && message->header.ackid == 1) {
        got_ack = 1;
        blight_message_deref(message);
        break;
      }
      blight_message_deref(message);
    }
  }
  assert(got_ack);
  return 1;
}
blight_buf_t*
test_blight_create_buffer() {
  blight_buf_t* buf =
    blight_create_buffer(10, 10, 100, 100, 100 * 2, Format_RGB16, 1.0);
  assert(buf != NULL);
  assert(buf->x == 10);
  assert(buf->y == 10);
  assert(buf->width == 100);
  assert(buf->height == 100);
  assert(buf->stride == 200);
  assert(buf->format == Format_RGB16);
  assert(buf->data != NULL);
  return buf;
}
blight_surface_id_t
test_blight_add_surface(blight_buf_t* buf) {
  blight_surface_id_t identifier = blight_add_surface(bus, buf);
  assert(identifier > 0);
  return identifier;
}
void
test_blight_cast_to_repaint_packet() {
  assert(blight_cast_to_repaint_packet(NULL) == NULL);
  assert(errno == EINVAL);
  blight_message_t message;
  blight_header_t header;
  header.type = Invalid;
  header.ackid = 1;
  header.size = 0;
  message.header = header;
  message.data = NULL;
  assert(blight_cast_to_repaint_packet(&message) == NULL);
  assert(errno == EINVAL);
  message.header.type = Repaint;
  assert(blight_cast_to_repaint_packet(&message) == NULL);
  assert(errno == ENODATA);
  blight_packet_repaint_t data = {0};
  message.data = (blight_data_t)&data;
  assert(blight_cast_to_repaint_packet(&message) == NULL);
  assert(errno == EMSGSIZE);
  message.header.size = sizeof(blight_packet_repaint_t);
  blight_packet_repaint_t* packet = blight_cast_to_repaint_packet(&message);
  assert(errno == 0);
  assert(packet != NULL);
  assert(packet->x == 0);
  assert(packet->y == 0);
  assert(packet->width == 0);
  assert(packet->height == 0);
  assert(packet->waveform == 0);
  assert(packet->marker == 0);
  assert(packet->identifier == 0);
}
void
test_blight_cast_to_move_packet() {
  assert(blight_cast_to_move_packet(NULL) == NULL);
  assert(errno == EINVAL);
  blight_message_t message;
  blight_header_t header;
  header.type = Invalid;
  header.ackid = 1;
  header.size = 0;
  message.header = header;
  message.data = NULL;
  assert(blight_cast_to_move_packet(&message) == NULL);
  assert(errno == EINVAL);
  message.header.type = Move;
  assert(blight_cast_to_move_packet(&message) == NULL);
  assert(errno == ENODATA);
  blight_packet_move_t data = {0};
  message.data = (blight_data_t)&data;
  assert(blight_cast_to_move_packet(&message) == NULL);
  assert(errno == EMSGSIZE);
  message.header.size = sizeof(blight_packet_move_t);
  blight_packet_move_t* packet = blight_cast_to_move_packet(&message);
  assert(errno == 0);
  assert(packet != NULL);
  assert(packet->identifier == 0);
  assert(packet->x == 0);
  assert(packet->y == 0);
}
void
test_blight_cast_to_surface_info_packet() {
  assert(blight_cast_to_surface_info_packet(NULL) == NULL);
  assert(errno == EINVAL);
  blight_message_t message;
  blight_header_t header;
  header.type = Invalid;
  header.ackid = 1;
  header.size = 0;
  message.header = header;
  message.data = NULL;
  assert(blight_cast_to_surface_info_packet(&message) == NULL);
  assert(errno == EINVAL);
  message.header.type = Info;
  assert(blight_cast_to_surface_info_packet(&message) == NULL);
  assert(errno == ENODATA);
  blight_packet_surface_info_t data = {0};
  message.data = (blight_data_t)&data;
  assert(blight_cast_to_surface_info_packet(&message) == NULL);
  assert(errno == EMSGSIZE);
  message.header.size = sizeof(blight_packet_surface_info_t);
  blight_packet_surface_info_t* packet =
    blight_cast_to_surface_info_packet(&message);
  assert(errno == 0);
  assert(packet != NULL);
  assert(packet->x == 0);
  assert(packet->y == 0);
  assert(packet->width == 0);
  assert(packet->height == 0);
  assert(packet->stride == 0);
  assert(packet->format == 0);
}

struct _test_blight_wait_for_read_thread_args {
  int fd;
  blight_data_t data;
};
void*
_test_blight_wait_for_read_thread(void* vargs) {
  struct _test_blight_wait_for_read_thread_args* args = vargs;
  write(args->fd, args->data, 10);
  return NULL;
}
void
test_blight_wait_for_read() {
  int fds[2];
  assert(
    socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds) != -1 &&
    "Failed to create socket pair"
  );
  int clientFd = fds[0];
  int serverFd = fds[1];
  blight_data_t data = malloc(10);
  assert(data != NULL && "Malloc failed");
  struct _test_blight_wait_for_read_thread_args args;
  args.fd = serverFd;
  args.data = data;
  pthread_t tid;
  assert(
    pthread_create(
      &tid, NULL, _test_blight_wait_for_read_thread, (void*)&args
    ) == 0 &&
    "Failed to start background thread"
  );
  int res = blight_wait_for_read(clientFd, 1000);
  assert(res == 0);
  pthread_join(tid, NULL);
  free(data);
  close(clientFd);
  close(serverFd);
}
void
test_blight_recv() {
  int fds[2];
  assert(
    socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds) != -1 &&
    "Failed to create socket pair"
  );
  int clientFd = fds[0];
  int serverFd = fds[1];
  blight_data_t data = malloc(10);
  assert(data != NULL && "Malloc failed");
  int res = blight_recv(clientFd, &data, 10);
  assert(-res == EAGAIN);
  write(serverFd, data, 10);
  blight_data_t data2 = NULL;
  res = blight_recv(clientFd, &data2, 10);
  assert(res == 0);
  assert(data2 != NULL);
  assert(memcmp(data, data2, 10) == 0);
  free(data);
  free(data2);
  close(clientFd);
  close(serverFd);
}
struct _test_blight_recv_blocking_thread_args {
  int fd;
  blight_data_t data;
};
void*
_test_blight_recv_blocking_thread(void* vargs) {
  struct _test_blight_recv_blocking_thread_args* args = vargs;
  write(args->fd, args->data, 10);
  return NULL;
}
void
test_blight_recv_blocking() {
  int fds[2];
  assert(
    socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds) != -1 &&
    "Failed to create socket pair"
  );
  int clientFd = fds[0];
  int serverFd = fds[1];
  blight_data_t data = malloc(10);
  assert(data != NULL && "Malloc failed");
  struct _test_blight_recv_blocking_thread_args args;
  args.fd = serverFd;
  args.data = data;
  pthread_t tid;
  assert(
    pthread_create(
      &tid, NULL, _test_blight_recv_blocking_thread, (void*)&args
    ) == 0 &&
    "Failed to start background thread"
  );
  blight_data_t data2 = NULL;
  assert(blight_recv(clientFd, &data2, 10) == 0);
  assert(data2 != NULL);
  assert(memcmp(data, data2, 10) == 0);
  pthread_join(tid, NULL);
  free(data);
  free(data2);
  close(clientFd);
  close(serverFd);
}
void
test_blight_send_blocking() {
  int fds[2];
  assert(
    socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds) != -1 &&
    "Failed to create socket pair"
  );
  int clientFd = fds[0];
  int serverFd = fds[1];
  blight_data_t data = malloc(10);
  assert(data != NULL && "Malloc failed");
  assert(blight_send_blocking(serverFd, data, 10) == 0);
  blight_data_t data2 = NULL;
  assert(blight_recv(clientFd, &data2, 10) == 0);
  assert(data2 != NULL);
  assert(memcmp(data, data2, 10) == 0);
  free(data);
  free(data2);
  close(clientFd);
  close(serverFd);
}
void
test_blight_event_from_buffer() {
  blight_input_buffer_t* buf = create_test_input_buffer();
  assert(buf != NULL);
  struct input_event* event = NULL;
  int res = blight_event_from_buffer(buf, &event, false);
  assert(res == 0);
  assert(event != NULL);
  assert(event->type == EV_KEY);
  assert(event->code == 42);
  assert(event->value == 1);
  res = blight_event_from_buffer(buf, &event, false);
  assert(res == -EAGAIN);
  blight_event_free(event);
  blight_input_buffer_deref(buf);
}
void
test_blight_surface_to_fbg(
  int fd,
  blight_surface_id_t _identifier,
  blight_buf_t* _buf
) {
  struct _fbg* fbg = blight_surface_to_fbg(fd, _identifier, _buf);
  assert(fbg == NULL);
  assert(errno == EINVAL);
  blight_buf_t* buf =
    blight_create_buffer(10, 10, 100, 100, 100 * 4, Format_RGB32, 1.0);
  assert(buf != NULL);
  blight_surface_id_t identifier = blight_add_surface(bus, buf);
  assert(identifier > 0);
  fbg = blight_surface_to_fbg(fd, identifier, buf);
  assert(fbg != NULL);
  assert(fbg->size == (int)(buf->height * buf->stride));
  fbg_clear(fbg, 0);
  fbg_rect(fbg, fbg->width / 2 - 32, fbg->height / 2 - 32, 16, 16, 0, 255, 0);
  fbg_draw(fbg);
  fbg_flip(fbg);
  fbg_close(fbg);
}
void
test_blight_move_surface(int fd) {
  blight_buf_t* buf =
    blight_create_buffer(10, 10, 100, 100, 100 * 4, Format_RGB32, 1.0);
  assert(buf != NULL);
  blight_surface_id_t identifier = blight_add_surface(bus, buf);
  assert(identifier > 0);
  struct _fbg* fbg = blight_surface_to_fbg(fd, identifier, buf);
  assert(fbg != NULL);
  assert(fbg->size == (int)(buf->height * buf->stride));
  fbg_clear(fbg, 0);
  fbg_rect(fbg, fbg->width / 2 - 32, fbg->height / 2 - 32, 16, 16, 0, 255, 0);
  fbg_draw(fbg);
  fbg_flip(fbg);
  int res = blight_move_surface(fd, identifier, buf, 200, 200);
  assert(res >= 0);
  assert(buf->x == 200);
  assert(buf->y == 200);
  fbg_draw(fbg);
  fbg_flip(fbg);
  // TODO - Figure out why box doesn't move, even though move event happened in
  // display server logs
  fbg_close(fbg);
  res = blight_remove_surface(fd, identifier);
  assert(res == 0);
}
void
test_blight_thread(int fd, blight_surface_id_t identifier) {
  struct blight_thread_t* thread = blight_start_connection_thread(fd);
  assert(thread != NULL);
  blight_data_t response = NULL;
  // Use unique ackid values to avoid collision with stale Acks left in
  // the socket buffer from earlier test_blight_move_surface messages
  // (which used ackid 0..4 via the global counter for Repaint, Move,
  // Repaint, Delete, Delete).
  static unsigned int ackid = 100;
  int res = blight_send_message(fd, Ping, ackid++, 0, NULL, 0, &response);
  assert(res == 0);
  assert(response == NULL);
  res = blight_send_message(fd, List, ackid++, 0, NULL, 0, &response);
  // We have one surface right now, the one from test_blight_add_surface
  // TODO - when using system display server instead of launching our own, res
  //        is 0
  assert(res == sizeof(blight_surface_id_t));
  assert(response != NULL);
  blight_surface_id_t id = *((blight_surface_id_t*)response);
  assert(id == identifier);
  free(response);
  blight_remove_surface(fd, identifier);
  res = blight_send_message(fd, List, ackid++, 0, NULL, 0, &response);
  assert(res == 0);
  assert(response == NULL);
  free(response);
  blight_connection_thread_deref(thread);
}
void
test_blight_surface_id_list(int fd) {
  // TODO - if test_blight_thread fails this call will fail as there is already
  // a thread running
  struct blight_thread_t* thread = blight_start_connection_thread(fd);
  assert(thread != NULL);
  struct blight_surface_id_list_t* list;
  int res = blight_list_surfaces(fd, &list);
  assert(res == 0);
  assert(list != NULL);
  assert(blight_surface_id_list_count(list) == 0);
  res = blight_surface_id_list_deref(list);
  assert(res == 0);
  blight_buf_t* buf =
    blight_create_buffer(10, 10, 100, 100, 100 * 4, Format_RGB32, 1.0);
  assert(buf != NULL);
  blight_surface_id_t identifier = blight_add_surface(bus, buf);
  assert(identifier > 0);
  res = blight_list_surfaces(fd, &list);
  assert(res == 0);
  assert(list != NULL);
  assert(blight_surface_id_list_count(list) == 1);
  blight_surface_id_t* data = blight_surface_id_list_data(list);
  assert(data != NULL);
  assert(*data == identifier);
  res = blight_surface_id_list_deref(list);
  assert(res == 0);
  res = blight_remove_surface(fd, identifier);
  assert(res == 0);
  res = blight_list_surfaces(fd, &list);
  assert(res == 0);
  assert(list != NULL);
  assert(blight_surface_id_list_count(list) == 0);
  res = blight_surface_id_list_deref(list);
  assert(res == 0);
  blight_connection_thread_deref(thread);
}
void
test_blight_surface_id_list_multiple(int fd) {
  struct blight_thread_t* thread = blight_start_connection_thread(fd);
  assert(thread != NULL);
  blight_surface_id_t expected[3];
  for (int i = 0; i < 3; i++) {
    blight_buf_t* buf =
      blight_create_buffer(10, 10, 100, 100, 100 * 4, Format_RGB32, 1.0);
    assert(buf != NULL);
    expected[i] = blight_add_surface(bus, buf);
    assert(expected[i] > 0);
    blight_buffer_deref(buf);
  }
  struct blight_surface_id_list_t* list;
  int res = blight_list_surfaces(fd, &list);
  assert(res == 0);
  assert(list != NULL);
  assert(blight_surface_id_list_count(list) == 3);
  blight_surface_id_t* data = blight_surface_id_list_data(list);
  assert(data != NULL);
  for (int i = 0; i < 3; i++) {
    int found = 0;
    for (unsigned int j = 0; j < blight_surface_id_list_count(list); j++) {
      if (data[j] == expected[i]) {
        found = 1;
        break;
      }
    }
    assert(found);
  }
  res = blight_surface_id_list_deref(list);
  assert(res == 0);
  for (int i = 0; i < 3; i++) {
    res = blight_remove_surface(fd, expected[i]);
    assert(res == 0);
  }
  res = blight_list_surfaces(fd, &list);
  assert(res == 0);
  assert(list != NULL);
  assert(blight_surface_id_list_count(list) == 0);
  res = blight_surface_id_list_deref(list);
  assert(res == 0);
  blight_connection_thread_deref(thread);
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wclobbered"
int
test_c() {
  fprintf(stderr, "********* Start testing of C tests *********\n");
  struct timeval start;
  gettimeofday(&start, NULL);
  TEST(test_blight_header_from_data, true);
  TEST(test_blight_message_from_data, true);
  TEST(test_blight_message_from_socket_rejects_zero_data, true);
  TEST(test_blight_dup_flags_independent, true);
  TEST(test_blight_fd_compare, true);
  TEST(test_blight_message_from_socket_nonblocking_returns_eagain, true);
  TEST(test_blight_message_from_socket_blocking_waits, true);
  TEST(test_blight_message_from_data_rejects_zero_data, true);
  TEST(test_blight_bus_connect_system, true);
  TEST(test_blight_service_available, bus != NULL);
  int fd = 0;
  TEST_EXPR(
    test_blight_service_open, fd = test_blight_service_open(), bus != NULL
  );
  TEST(test_blight_service_input_open, bus != NULL);
  int pingid = 0;
  TEST_EXPR(
    test_blight_message_from_socket,
    pingid = test_blight_message_from_socket(fd),
    fd > 0
  );
  TEST_EXPR(
    test_blight_send_message,
    pingid = test_blight_send_message(fd, pingid),
    fd > 0 && pingid >= 0
  );
  blight_buf_t* buf = NULL;
  TEST_EXPR(test_blight_create_buffer, buf = test_blight_create_buffer(), true);
  blight_surface_id_t identifier = 0;
  TEST_EXPR(
    test_blight_add_surface,
    identifier = test_blight_add_surface(buf),
    bus != NULL && buf != NULL
  );
  TEST(test_blight_cast_to_repaint_packet, true);
  TEST(test_blight_cast_to_move_packet, true);
  TEST(test_blight_cast_to_surface_info_packet, true);
  TEST(test_blight_recv, true);
  TEST(test_blight_wait_for_read, true);
  TEST(test_blight_recv_blocking, true);
  TEST(test_blight_send_blocking, true);
  TEST(test_blight_event_from_buffer, true);
  TEST_EXPR(
    test_blight_surface_to_fbg,
    test_blight_surface_to_fbg(fd, identifier, buf),
    bus != NULL && fd > 0 && buf != NULL && identifier > 0
  );
  TEST_EXPR(test_blight_move_surface, test_blight_move_surface(fd), fd > 0);
  TEST_EXPR(
    test_blight_thread,
    test_blight_thread(fd, identifier),
    fd > 0 && identifier > 0
  );
  TEST_EXPR(
    test_blight_surface_id_list, test_blight_surface_id_list(fd), fd > 0
  );
  TEST_EXPR(
    test_blight_surface_id_list_multiple,
    test_blight_surface_id_list_multiple(fd),
    fd > 0
  );

  if (fd > 0) {
    blight_service_deref(fd);
  }
  if (buf != NULL) {
    blight_buffer_deref(buf);
  }
  if (bus != NULL) {
    blight_bus_deref(bus);
  }

  struct timeval end;
  gettimeofday(&end, NULL);
  unsigned int elapsed = (end.tv_sec - start.tv_sec) * 1000.0 +
                         (end.tv_usec - start.tv_usec) / 1000.0;
  fprintf(
    stderr,
    "Totals: %d passed, %d failed, %d skipped, 0 blacklisted, %ums\n",
    total_tests - failed_tests - skipped_tests,
    failed_tests,
    skipped_tests,
    elapsed
  );
  fprintf(stderr, "********* Finished testing of C tests *********\n");
  return failed_tests;
}
#pragma GCC diagnostic pop
