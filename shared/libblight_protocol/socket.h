/*!
 * \addtogroup BlightProtocol
 * @{
 * \file
 */
#pragma once
#include "libblight_protocol.h"

#ifdef __cplusplus
#include <optional>

namespace BlightProtocol {
  /*!
   * \brief Non-blocking receive data from a socket.
   * \param fd The socket.
   * \param size Size of the data to receive.
   * \param attempts Number of attempts to receive data.
   * \param timeout Timeout to wait for data per attempt.
   * \return The data if it was received.
   * \note The caller is responsible for deallocating the returned data with
   * \c delete[]
   */
  LIBBLIGHT_PROTOCOL_EXPORT std::optional<blight_data_t> recv(
    int fd,
    ssize_t size,
    unsigned int attempts = 5,
    unsigned int timeout = 50
  );
  /*!
   * \brief receive data from a socket
   * \param fd The socket.
   * \param size Size of the data to receive
   * \return The data if it was received without error.
   * \note The caller is responsible for deallocating the returned data with
   * \c delete[]
   */
  LIBBLIGHT_PROTOCOL_EXPORT std::optional<blight_data_t>
  recv_blocking(int fd, ssize_t size);
  /*!
   * \brief Send data to a socket.
   * \param fd The socket
   * \param data The data to send.
   * \param size The size of the data to send.
   * \return If the data was sent without error.
   */
  LIBBLIGHT_PROTOCOL_EXPORT bool
  send_blocking(int fd, const blight_data_t data, ssize_t size);
  /*!
   * \brief Wait until a socket is ready to send data.
   * \param fd The socket
   * \param timeout Timeout
   * \return If the socket is ready to send data.
   */
  LIBBLIGHT_PROTOCOL_EXPORT bool wait_for_send(int fd, int timeout = -1);
  /*!
   * \brief Wait until a socket is ready for us to receive data.
   * \param fd The socket
   * \param timeout Timeout
   * \return If the socket is ready for us to receive data.
   */
  LIBBLIGHT_PROTOCOL_EXPORT bool wait_for_read(int fd, int timeout = -1);
  /*!
   * \brief Duplicate a file descriptor to allow independent flags
   * \param fd The original file descriptor
   * \return New file descriptor on success, -1 on error with errno set
   */
  LIBBLIGHT_PROTOCOL_EXPORT int dup_fd(int fd);
  /*!
   * \brief Compare two file descriptors to check if they refer to the same file
   * \param fd1 First file descriptor
   * \param fd2 Second file descriptor
   * \retval  0 Same file descriptor
   * \retval -1 Different underlying files
   * \retval -2 Error occurred
   */
  LIBBLIGHT_PROTOCOL_EXPORT int fd_compare(int fd1, int fd2);
} // namespace BlightProtocol
#define blight_data_t BlightProtocol::blight_data_t
extern "C" {
#endif

/*!
 * \brief Receive data from a socket
 * \param fd The socket.
 * \param size Size of the data to receive
 * \param data The data if it was received without error.
 * \return 0 if data was received without error
 * \note The caller is responsible for deallocating the returned data with
 * \c free
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_recv(int fd, blight_data_t* data, ssize_t size);
/*!
 * \brief Receive data from a socket, blocking until data is received.
 * \param fd The socket.
 * \param size Size of the data to receive
 * \param data The data if it was received without error.
 * \return 0 if data was received without error
 * \note The caller is responsible for deallocating the returned data with
 * \c free
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_recv_blocking(int fd, blight_data_t* data, ssize_t size);
/*!
 * \brief Send data to a socket.
 * \param fd The socket
 * \param data The data to send.
 * \param size The size of the data to send.
 * \return 0 if the data was sent without error.
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_send_blocking(int fd, const blight_data_t data, ssize_t size);
/*!
 * \brief Wait until a socket is ready to send data.
 * \param fd The socket
 * \param timeout Timeout. -1 will wait forever
 * \return If the socket is ready for us to send data it returns 0.
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_wait_for_send(int fd, int timeout);
/*!
 * \brief Wait until a socket is ready for us to receive data.
 * \param fd The socket
 * \param timeout Timeout. -1 will wait forever
 * \return If the socket is ready for us to receive data it returns 0.
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_wait_for_read(int fd, int timeout);
/*!
 * \brief Duplicate a file descriptor to allow independent flags
 * \param fd The original file descriptor
 * \return New file descriptor on success, -1 on error with errno set
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_dup(int fd);
/*!
 * \brief Compare two file descriptors to check if they refer to the same file
 * \param fd1 First file descriptor
 * \param fd2 Second file descriptor
 * \retval  0 Same file descriptor
 * \retval -1 Different underlying files
 * \retval -2 Error occurred
 */
LIBBLIGHT_PROTOCOL_EXPORT int
blight_fd_compare(int fd1, int fd2);

#ifdef __cplusplus
}
#undef blight_data_t
#endif
/*! @} */
