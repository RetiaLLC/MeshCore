#pragma once

#include "BaseSerialInterface.h"
#include <Arduino.h>

class ArduinoSerialInterface : public BaseSerialInterface {
  bool _isEnabled;
  uint8_t _state;
  uint16_t _frame_len;
  uint16_t rx_len;
  Stream* _serial;
  uint8_t rx_buf[MAX_FRAME_SIZE];
#ifdef SERIAL_WRITE_STALL_MS
  // one outgoing frame (3 byte header + payload), written only as fast as the port takes it
  uint8_t tx_pend[MAX_FRAME_SIZE + 3];
  uint16_t tx_pend_len = 0, tx_pend_pos = 0;
  bool tx_stalled = false;
  bool pumpPending(unsigned long budget_ms);
#endif

public:
  ArduinoSerialInterface() { _isEnabled = false; _state = 0; }

  void begin(Stream& serial) { 
    _serial = &serial; 
  #ifdef RAK_4631
    pinMode(WB_IO2, OUTPUT);
  #endif  
  }

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _isEnabled; }

  bool isConnected() const override;

  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
};