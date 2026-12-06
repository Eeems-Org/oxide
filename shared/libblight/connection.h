/*!
 * \addtogroup Blight
 * @{
 * \file
 */
#pragma once
#include <libblight_protocol.h>
#include <libblight_protocol/ringsocket.h>
#include <linux/input.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <thread>
#include <vector>

#include "libblight_global.h"
#include "types.h"

namespace Blight {
  class Connection;
  /*!
   * \brief Handle used for waiting for a response from the display server
   */
  typedef struct ackid_t {
    /*!
     * \brief Identifier
     */
    unsigned int ackid;
    bool done;
    /*!
     * \brief Return data size
     */
    unsigned int data_size;
    /*!
     * \brief Return data
     */
    shared_data_t data;
    std::mutex mutex;
    std::condition_variable condition;
    ackid_t(
      unsigned int ackid = 0,
      unsigned int data_size = 0,
      data_t data = nullptr
    );
    ~ackid_t();
    /*!
     * \brief Wait for the reply to return
     * \param timeout Timeout
     */
    bool wait(int timeout = 0);
    void notify_all();
  } ackid_t;
  /*!
   * \brief Shared pointer to ackid_t
   */
  typedef std::shared_ptr<ackid_t> ackid_ptr_t;
  /*!
   * \brief Optional response of ackid_ptr_t
   */
  typedef std::optional<ackid_ptr_t> maybe_ackid_ptr_t;
  /*!
   * \brief Display server connection
   */
  class LIBBLIGHT_EXPORT Connection {
  public:
    /*!
     * \brief Create a new connection instance
     * \param fd Connection socket descriptor
     */
    Connection(int fd);
    ~Connection();
    /*!
     * \brief Connection socket descriptor
     * \return Connection socket descriptor
     */
    int handle();
    /*!
     * \brief Open a buffer for an input event devcie
     * \param device Input device number
     * \return Input device buffer
     */
    std::shared_ptr<input_buffer_t> open_input(unsigned short device);
    /*!
     * \brief Run a callback when the socket disconnects from the display
     *        server
     * \param callback Callback to run.
     */
    void onDisconnect(std::function<void(int)> callback);
    /*!
     * \brief Run a callback when a surface is deleted by another connection
     * \param callback Callback to run.
     */
    void onSurfaceDeleted(std::function<void(surface_id_t)> callback);
    /*!
     * \brief Read a message from the display server connection
     * \return A message
     */
    message_ptr_t read();
    /*!
     * \brief Read an input event from an input event device buffer
     * \param device Input event device number
     * \param blocking If this call should block until an event is available
     * \return The input event
     */
    std::optional<input_event>
    read_event(unsigned short device, bool blocking = false);
    /*!
     * \brief Send a message to the display server
     * \param type Type of message
     * \param data Data to send
     * \param size Size of data
     * \param __ackid Unique identifier to use, will automatically generate
     * if set to 0
     * \return ack_ptr_t if the message was sent
     */
    maybe_ackid_ptr_t
    send(MessageType type, data_t data, size_t size, unsigned int __ackid = 0);
    /*!
     * \brief Ping the server
     * \param timeout Timeout
     * \return Duration of ping
     */
    std::optional<std::chrono::duration<double>> ping(int timeout = 0);
    /*!
     * \brief Wait for a marker to complete repainting on the display server
     * \param marker Maker to wait on
     */
    void waitForMarker(unsigned int marker);
    /*!
     * \brief Repaint a portion of a surface
     * \param identifier Surface identifier
     * \param x X offset on the surface
     * \param y Y offset on the surface
     * \param width Width to repaint
     * \param height Height to repaint
     * \param waveform Waveform to use
     * \param contentType Content type hint
     * \param marker Marker
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t repaint(
      surface_id_t identifier,
      int x,
      int y,
      unsigned int width,
      unsigned int height,
      WaveformMode waveform = WaveformMode::UI,
      ContentType contentType = ContentType::Color,
      UpdateMode mode = UpdateMode::PartialUpdate,
      unsigned int marker = 0
    );
    /*!
     * \brief Repaint a portion of a surface
     * \param buf Buffer representing surface
     * \param x X offset on the surface
     * \param y Y offset on the surface
     * \param width Width to repaint
     * \param height Height to repaint
     * \param waveform Waveform to use
     * \param contentType Content type hint
     * \param marker Marker
     * \return ack_ptr_t if there was no error
     */
    inline maybe_ackid_ptr_t repaint(
      shared_buf_t buf,
      int x,
      int y,
      int width,
      int height,
      WaveformMode waveform = WaveformMode::UI,
      ContentType contentType = ContentType::Color,
      UpdateMode mode = UpdateMode::PartialUpdate,
      unsigned int marker = 0
    ) {
      return repaint(
        buf->surface, x, y, width, height, waveform, contentType, mode, marker
      );
    }
    /*!
     * \brief Repaint a surface
     * \param buf Buffer representing surface
     * \param waveform Waveform to use
     * \param contentType Content type hint
     * \param marker Marker
     * \return ack_ptr_t if there was no error
     */
    inline maybe_ackid_ptr_t repaint(
      shared_buf_t buf,
      WaveformMode waveform = WaveformMode::UI,
      ContentType contentType = ContentType::Color,
      UpdateMode mode = UpdateMode::PartialUpdate,
      unsigned int marker = 0
    ) {
      return repaint(
        buf->surface,
        buf->x,
        buf->y,
        buf->width,
        buf->height,
        waveform,
        contentType,
        mode,
        marker
      );
    }
    /*!
     * \brief Move a surface
     * \param buf Buffer representing surface
     * \param x X coordinate to move to
     * \param y Y coordinate to move to
     */
    void move(shared_buf_t buf, int x, int y);
    /*!
     * \brief move
     * \param identifier Surface identifier
     * \param x X coordinate to move to
     * \param y Y coordinate to move to
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t move(surface_id_t identifier, int x, int y);
    /*!
     * \brief Resize a surface
     * \param buf Buffer representing surface
     * \param width Width of new surface
     * \param height Height of new surface
     * \param stride Bytes per line in the buffer
     * \param new_data New data to use for the buffer
     * \return New shared_buf_t if there was no error
     */
    std::optional<shared_buf_t> resize(
      shared_buf_t buf,
      int width,
      int height,
      int stride,
      data_t new_data
    );
    /*!
     * \brief Raise a surface
     * \param identifier Surface identifier
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t raise(surface_id_t identifier);
    /*!
     * \brief Raise a surface
     * \param buf Buffer representing surface
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t raise(shared_buf_t buf);
    /*!
     * \brief Lower a surface
     * \param identifier Surface identifier
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t lower(surface_id_t identifier);
    /*!
     * \brief Lower a surface
     * \param buf Buffer representing surface
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t lower(shared_buf_t buf);
    /*!
     * \brief Get a buffer
     * \param identifier Surface identifier
     * \return ack_ptr_t if there was no error
     */
    std::optional<shared_buf_t> getBuffer(surface_id_t identifier);
    /*!
     * \brief Get the list of buffers for the connection
     * \return List of buffers for the connection
     */
    std::vector<shared_buf_t> buffers();
    /*!
     * \brief Remove a surface
     * \param buf Buffer representing surface
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t remove(shared_buf_t buf);
    /*!
     * \brief Remove a surface
     * \param identifier Surface identifier
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t remove(surface_id_t identifier);
    /*!
     * \brief Get the list of surfaces for the connection
     * \return List of surfaces identifiers
     */
    std::vector<surface_id_t> surfaces();
    /*!
     * \brief Make the current connection the focused connection, which
     * recieves input events
     */
    void focused();
    /*!
     * \brief Show, hide or clear ghosted content on the display
     * \param mode  The ghost-control action to perform.
     * \return ack_ptr_t if there was no error
     */
    maybe_ackid_ptr_t ghostControl(GhostControlMode mode);

  private:
    int m_fd;
    std::map<unsigned short, std::shared_ptr<input_buffer_t>> m_inputBuffers;
    std::atomic<bool> stop_requested;
    std::vector<std::function<void(int)>> disconnectCallbacks;
    std::vector<std::function<void(surface_id_t)>> surfaceDeletedCallbacks;
    std::thread thread;
    std::mutex mutex;
    std::shared_ptr<BlightProtocol::DuplexRingSocket> socket;
    static void run(Connection* connection);
  };
} // namespace Blight
/*! @} */
