#pragma once

#include "esphome/core/component.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"

#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <ir_Argo.h>

namespace esphome {
namespace argo_wrem3 {

/// ESPHome climate component for Argo A/C units using the WREM-3 remote
/// protocol (e.g. Argo Ulisse 13 DCI ECO), wrapping IRremoteESP8266's
/// IRArgoAC_WREM3 implementation. Supports TX (control), RX (state sync from
/// the original remote) and periodic iFeel room-temperature reports.
class ArgoWrem3Climate : public climate::Climate, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_transmitter_pin(uint8_t pin) { this->tx_pin_ = pin; }
  void set_receiver_pin(uint8_t pin) {
    this->rx_pin_ = pin;
    this->has_rx_ = true;
  }
  void set_sensor(sensor::Sensor *sensor) { this->sensor_ = sensor; }
  void set_ifeel(bool ifeel) { this->ifeel_ = ifeel; }
  void set_ifeel_interval(uint32_t interval_ms) { this->ifeel_interval_ = interval_ms; }
  void set_supports_heat(bool supports_heat) { this->supports_heat_ = supports_heat; }

  /// Send a WREM-3 config frame (remote parameter), e.g. P12 = 30:
  /// id(my_argo).send_config(12, 30);
  void send_config(uint8_t param, uint8_t value);
  /// Send an iFeel temperature report immediately.
  void send_ifeel_now();

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  void transmit_state_();
  void send_frame_();
  void handle_received_();
  void publish_from_remote_(const uint8_t *state, uint16_t length);

  uint8_t tx_pin_{3};
  uint8_t rx_pin_{4};
  bool has_rx_{false};
  bool ifeel_{false};
  uint32_t ifeel_interval_{150000};
  bool supports_heat_{false};
  sensor::Sensor *sensor_{nullptr};

  IRArgoAC_WREM3 *ac_{nullptr};
  IRrecv *recv_{nullptr};
  decode_results results_;
};

}  // namespace argo_wrem3
}  // namespace esphome
