#pragma once

#include "esphome/core/component.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/components/sensor/sensor.h"

#include <IRremoteESP8266.h>
#include <IRsend.h>
#include <ir_Argo.h>

#include <functional>

namespace esphome {
namespace argo_wrem3 {

/// ESPHome climate component for Argo A/C units using the WREM-3 remote
/// protocol (e.g. Argo Ulisse 13 DCI ECO), wrapping IRremoteESP8266's
/// IRArgoAC_WREM3 implementation. The library is only used to build and parse
/// Argo frames on the byte level (incl. checksums); the actual IR pulses are
/// sent and received through ESPHome's remote_transmitter/remote_receiver,
/// which use the ESP32 RMT peripheral for interrupt-proof hardware timing.
/// Supports TX (control), RX (state sync from the original remote) and
/// periodic iFeel room-temperature reports.
class ArgoWrem3Climate : public climate::Climate,
                         public Component,
                         public remote_base::RemoteReceiverListener,
                         public remote_base::RemoteTransmittable {
 public:
  void setup() override;
  void dump_config() override;

  void set_sensor(sensor::Sensor *sensor) { this->sensor_ = sensor; }
  void set_ifeel(bool ifeel) { this->ifeel_ = ifeel; }
  void set_ifeel_interval(uint32_t interval_ms) { this->ifeel_interval_ = interval_ms; }
  void set_supports_heat(bool supports_heat) { this->supports_heat_ = supports_heat; }
  void set_supports_dry(bool supports_dry) { this->supports_dry_ = supports_dry; }
  void set_resend_delay(uint32_t delay_ms) { this->resend_delay_ = delay_ms; }

  /// Called by the remote_receiver with every decoded raw IR capture.
  bool on_receive(remote_base::RemoteReceiveData data) override;

  /// Send a WREM-3 config frame (remote parameter), e.g. P12 = 30:
  /// id(my_argo).send_config(12, 30);
  void send_config(uint8_t param, uint8_t value);
  /// Send an iFeel temperature report immediately.
  void send_ifeel_now();
  /// Re-send the current entity state (incl. "off") as a fresh AC_CONTROL
  /// frame — for template buttons and automations:
  /// id(my_argo).resend_state();
  void resend_state();

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  void transmit_state_();
  void send_frame_();
  /// Schedule the single confirmation repeat of the latest state. Re-arming
  /// replaces a pending repeat, so only the newest state is ever repeated.
  void schedule_resend_();
  /// Transmissions collide on the air when triggered back-to-back (an
  /// AC_CONTROL frame occupies ~130 ms of IR time, and the RMT transmitter is
  /// non-blocking). Returns true if enough time has passed since the previous
  /// frame; otherwise schedules `retry` for when the air is free again and
  /// returns false. Re-arming the same slot replaces a pending retry.
  bool tx_ready_(const char *slot, std::function<void()> &&retry);
  /// The receiver also hears everything our own transmitter sends; match
  /// against the recently transmitted frames to tell those echoes apart from
  /// a real remote transmission.
  bool is_own_echo_(const uint8_t *bytes, uint16_t nbytes) const;
  /// Decode a raw IR capture into Argo frame bytes (LSB-first). Tries the
  /// polarity given by `invert` (receiver modules are usually active-low, but
  /// this keeps us independent of the pin's inverted: setting).
  bool decode_frame_(const remote_base::RawTimings &raw, bool invert, uint8_t *bytes,
                     uint16_t *nbytes);
  void publish_from_remote_(const uint8_t *state, uint16_t length);

  bool ifeel_{false};
  uint32_t ifeel_interval_{150000};
  bool supports_heat_{false};
  bool supports_dry_{false};
  uint32_t resend_delay_{3000};  // 0 = confirmation repeat disabled
  /// Ring buffer of recent transmissions. Echo matching must survive bursts:
  /// a frame's echo can arrive after a newer frame was already sent, so a
  /// single "last frame" slot would misread that echo as remote input.
  struct TxRecord {
    uint8_t bytes[kArgoStateLength]{};
    uint16_t len{0};
    uint32_t ms{0};
  };
  TxRecord tx_history_[4];
  uint8_t tx_history_next_{0};
  uint32_t last_tx_ms_{0};  // 0 = nothing transmitted yet
  sensor::Sensor *sensor_{nullptr};

  IRArgoAC_WREM3 *ac_{nullptr};
};

}  // namespace argo_wrem3
}  // namespace esphome
