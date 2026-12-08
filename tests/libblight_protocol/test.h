#pragma once

#include <libblight_protocol.h>
#include <libblight_protocol/socket.h>

#ifdef __cplusplus
extern "C" {
BlightProtocol::blight_input_buffer_t*
#else
blight_input_buffer_t*
#endif
create_test_input_buffer();

int
create_test_connection_fd();
int
test_ring_socket_write(int fd, const void* data, size_t size);
void
test_ring_socket_close(int fd);

int
test_c();
#ifdef __cplusplus
}
#endif
