#include "ArduinoSerialInterface.h"

#define RECV_STATE_IDLE        0
#define RECV_STATE_HDR_FOUND   1
#define RECV_STATE_LEN1_FOUND  2
#define RECV_STATE_LEN2_FOUND  3

void ArduinoSerialInterface::enable() { 
  _isEnabled = true;
  _state = RECV_STATE_IDLE;
}
void ArduinoSerialInterface::disable() {
  _isEnabled = false;
}

bool ArduinoSerialInterface::isConnected() const { 
  return true;   // no way of knowing, so assume yes
}

#ifdef SERIAL_WRITE_STALL_MS
/*
  Bounded write, for a port that can stop taking data: a USB serial port whose host has stopped reading.
  Many hosts do not tell the device when a program closes the port (Linux with pyserial leaves DTR set), so
  the device cannot know that nobody is listening. Arduino-ESP32's USBCDC::write() then waits for room in its
  64 byte buffer forever, and because that wait is in the main loop the whole node stops: no receive, no
  acknowledgements, nothing until some program opens the port and reads.

  Here a frame is only handed to the port in pieces that fit (availableForWrite), and we stop waiting after
  SERIAL_WRITE_STALL_MS without progress. A frame the host took nothing of is dropped. A frame the host took
  part of keeps its remainder in tx_pend, and that goes out first when the host reads again, so the framing
  the host sees is never cut in the middle. Further frames are dropped while the port is stalled (the app
  re-syncs when it comes back: messages stay in the offline queue until the app fetches them).

  Needs a Stream with a real availableForWrite(). Only built when SERIAL_WRITE_STALL_MS is defined.
*/
bool ArduinoSerialInterface::pumpPending(unsigned long budget_ms) {
  unsigned long last_progress = millis();
  while (tx_pend_pos < tx_pend_len) {
    int space = _serial->availableForWrite();
    size_t wrote = 0;
    if (space > 0) {
      size_t n = tx_pend_len - tx_pend_pos;
      if (n > (size_t)space) n = space;
      wrote = _serial->write(&tx_pend[tx_pend_pos], n);
    }
    if (wrote > 0) {
      tx_pend_pos += wrote;
      last_progress = millis();
      tx_stalled = false;
      budget_ms = SERIAL_WRITE_STALL_MS;   // the port is moving again
    } else {
      if ((unsigned long)(millis() - last_progress) >= budget_ms) {
        tx_stalled = true;
        return false;   // host is not reading
      }
      delay(1);
    }
  }
  tx_pend_len = tx_pend_pos = 0;
  return true;
}

bool ArduinoSerialInterface::isWriteBusy() const {
  return tx_pend_len > 0;
}

size_t ArduinoSerialInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    // frame is too big!
    return 0;
  }
  if (tx_pend_len > 0 && !pumpPending(tx_stalled ? 0 : SERIAL_WRITE_STALL_MS)) {
    return 0;   // the previous frame is still waiting for the host: drop this one
  }
  tx_pend[0] = '>';
  tx_pend[1] = (len & 0xFF);  // LSB
  tx_pend[2] = (len >> 8);    // MSB
  memcpy(&tx_pend[3], src, len);
  tx_pend_len = len + 3;
  tx_pend_pos = 0;
  if (pumpPending(tx_stalled ? 0 : SERIAL_WRITE_STALL_MS)) {
    return len;
  }
  if (tx_pend_pos == 0) {   // the host took nothing of it: drop the frame whole
    tx_pend_len = 0;
    return 0;
  }
  return len;   // partly out: the rest follows when the host reads again
}
#else
bool ArduinoSerialInterface::isWriteBusy() const {
  return false;
}

size_t ArduinoSerialInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    // frame is too big!
    return 0;
  }

  uint8_t hdr[3];
  hdr[0] = '>';
  hdr[1] = (len & 0xFF);  // LSB
  hdr[2] = (len >> 8);    // MSB

  _serial->write(hdr, 3);
  return _serial->write(src, len);
}
#endif

size_t ArduinoSerialInterface::checkRecvFrame(uint8_t dest[]) {
#ifdef SERIAL_WRITE_STALL_MS
  if (tx_pend_len > 0) pumpPending(0);   // finish a frame the host was slow to take, without waiting
#endif
  while (_serial->available()) {
    int c = _serial->read();
    if (c < 0) break;

    switch (_state) {
      case RECV_STATE_IDLE:
        if (c == '<') {
          _state = RECV_STATE_HDR_FOUND;
        }
        break;
      case RECV_STATE_HDR_FOUND:
        _frame_len = (uint8_t)c;   // LSB
        _state = RECV_STATE_LEN1_FOUND;
        break;
      case RECV_STATE_LEN1_FOUND:
        _frame_len |= ((uint16_t)c) << 8;   // MSB
        rx_len = 0;
        _state = _frame_len > 0 ? RECV_STATE_LEN2_FOUND : RECV_STATE_IDLE;
        break;
      default:
        if (rx_len < MAX_FRAME_SIZE) {
          rx_buf[rx_len] = (uint8_t)c;   // rest of frame will be discarded if > MAX
        }
        rx_len++;
        if (rx_len >= _frame_len) {  // received a complete frame?
          if (_frame_len > MAX_FRAME_SIZE) _frame_len = MAX_FRAME_SIZE;    // truncate
          memcpy(dest, rx_buf, _frame_len);
          _state = RECV_STATE_IDLE;  // reset state, for next frame
          return _frame_len;
        }
    }
  }
  return 0;
}
