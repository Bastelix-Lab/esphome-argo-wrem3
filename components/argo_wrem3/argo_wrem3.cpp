#include "argo_wrem3.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/macros.h"
#include "esphome/core/version.h"

#include <cstring>

namespace esphome {
namespace argo_wrem3 {

static const char *const TAG = "argo_wrem3";

// Argo IR timings, taken from IRremoteESP8266 ir_Argo.cpp (v2.9.0).
// Frames are sent LSB-first per byte; WREM-3 requires the trailing footer mark.
static const uint16_t ARGO_HDR_MARK = 6400;
static const uint16_t ARGO_HDR_SPACE = 3300;
static const uint16_t ARGO_BIT_MARK = 400;
static const uint16_t ARGO_ONE_SPACE = 2200;
static const uint16_t ARGO_ZERO_SPACE = 900;
static const uint32_t ARGO_FREQUENCY = 38000;

// Largest frame we ever need to decode: WREM-2 AC control (12 bytes); the
// WREM-3 frames are 2 (iFeel), 4 (config), 6 (AC control) or 9 (timer) bytes.
static const uint16_t ARGO_MAX_BYTES = kArgoStateLength;

// Minimum spacing between our own transmissions, start-to-start. An
// AC_CONTROL frame occupies ~130 ms of IR air time; the RMT transmitter is
// non-blocking, so back-to-back sends (HA scripts/scenes fire climate calls
// within milliseconds) overlap on the air and the A/C decodes garbage.
// 300 ms also leaves the receiver enough idle time to close the previous
// frame's echo capture before the next frame starts.
static const uint32_t MIN_TX_GAP_MS = 300;

void ArgoWrem3Climate::setup() {
  // The pin is a dummy: begin() is never called, so the library never touches
  // any GPIO. It only serves as the WREM-3 frame encoder/decoder.
  this->ac_ = new IRArgoAC_WREM3(255);  // NOLINT

  if (this->sensor_ != nullptr) {
    this->sensor_->add_on_state_callback([this](float state) {
      this->current_temperature = state;
      this->publish_state();
    });
    if (this->sensor_->has_state())
      this->current_temperature = this->sensor_->state;
  }

  auto restore = this->restore_state_();
  if (restore.has_value()) {
    restore->apply(this);
    // States saved by firmware builds that still exposed CLIMATE_MODE_AUTO
    // must map onto the mode advertised in the traits today.
    if (this->mode == climate::CLIMATE_MODE_AUTO)
      this->mode = climate::CLIMATE_MODE_HEAT_COOL;
  } else {
    this->mode = climate::CLIMATE_MODE_OFF;
    this->target_temperature = 24;
    this->fan_mode = climate::CLIMATE_FAN_AUTO;
    this->preset = climate::CLIMATE_PRESET_NONE;
  }

  if (this->ifeel_ && this->sensor_ != nullptr) {
    this->set_interval("ifeel", this->ifeel_interval_, [this]() { this->send_ifeel_now(); });
  }
}

void ArgoWrem3Climate::dump_config() {
  ESP_LOGCONFIG(TAG, "Argo WREM-3 Climate:");
  ESP_LOGCONFIG(TAG, "  TX: via remote_transmitter (RMT)");
  ESP_LOGCONFIG(TAG, "  iFeel reports: %s (interval: %u ms)", YESNO(this->ifeel_),
                this->ifeel_interval_);
  ESP_LOGCONFIG(TAG, "  Heat mode: %s", YESNO(this->supports_heat_));
  ESP_LOGCONFIG(TAG, "  Dry mode: %s", YESNO(this->supports_dry_));
  if (this->resend_delay_ > 0) {
    ESP_LOGCONFIG(TAG, "  Confirmation repeat: after %u ms", this->resend_delay_);
  } else {
    ESP_LOGCONFIG(TAG, "  Confirmation repeat: disabled");
  }
  this->dump_traits_(TAG);
}

climate::ClimateTraits ArgoWrem3Climate::traits() {
  auto traits = climate::ClimateTraits();
  // ESPHome 2026.5.0 removed set_supports_current_temperature() in favour of
  // feature flags; older versions only have the setter. Support both.
#if defined(ESPHOME_VERSION_CODE) && ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 5, 0)
  if (this->sensor_ != nullptr)
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
#else
  traits.set_supports_current_temperature(this->sensor_ != nullptr);
#endif
  traits.set_visual_min_temperature(kArgoMinTemp);
  traits.set_visual_max_temperature(kArgoMaxTemp);
  traits.set_visual_target_temperature_step(1.0f);
  traits.set_visual_current_temperature_step(0.1f);

  // Braced-init-lists construct either a std::set (ESPHome <= 2025.x) or the
  // newer ClimateModeMask/FiniteSetMask (ESPHome >= 2026.x) — compatible with
  // both. Heat and Dry are only offered for units that actually support them
  // (the Ulisse 13 DCI ECO has neither). The unit's "Auto" mode is exposed as
  // CLIMATE_MODE_HEAT_COOL, not CLIMATE_MODE_AUTO: HA treats "auto" as
  // schedule-driven and its thermostat card hides the target-temperature dial
  // in that mode, while "heat_cool" keeps the temperature adjustable.
  if (this->supports_heat_ && this->supports_dry_) {
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL,
                                climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY,
                                climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_HEAT});
  } else if (this->supports_heat_) {
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL,
                                climate::CLIMATE_MODE_FAN_ONLY, climate::CLIMATE_MODE_HEAT_COOL,
                                climate::CLIMATE_MODE_HEAT});
  } else if (this->supports_dry_) {
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL,
                                climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY,
                                climate::CLIMATE_MODE_HEAT_COOL});
  } else {
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL,
                                climate::CLIMATE_MODE_FAN_ONLY, climate::CLIMATE_MODE_HEAT_COOL});
  }

  traits.set_supported_fan_modes({climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_LOW,
                                  climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_HIGH});
  traits.set_supported_presets({climate::CLIMATE_PRESET_NONE, climate::CLIMATE_PRESET_BOOST,
                                climate::CLIMATE_PRESET_ECO});
  return traits;
}

void ArgoWrem3Climate::control(const climate::ClimateCall &call) {
  if (call.get_mode().has_value())
    this->mode = *call.get_mode();
  if (call.get_target_temperature().has_value())
    this->target_temperature = *call.get_target_temperature();
  if (call.get_fan_mode().has_value())
    this->fan_mode = *call.get_fan_mode();
  if (call.get_preset().has_value())
    this->preset = *call.get_preset();

  this->transmit_state_();
  this->schedule_resend_();
  this->publish_state();
}

void ArgoWrem3Climate::schedule_resend_() {
  if (this->resend_delay_ == 0)
    return;
  // Commands always go out immediately; this only arms the one confirmation
  // repeat. Re-using the same timeout name means every new command replaces a
  // pending repeat — only the latest state is ever sent twice.
  this->set_timeout("resend", this->resend_delay_, [this]() {
    ESP_LOGI(TAG, "Confirmation repeat: re-sending last state");
    this->transmit_state_();
  });
}

void ArgoWrem3Climate::resend_state() {
  ESP_LOGI(TAG, "Re-sending current state on request");
  this->transmit_state_();
  this->schedule_resend_();
}

bool ArgoWrem3Climate::tx_ready_(const char *slot, std::function<void()> &&retry) {
  if (this->last_tx_ms_ == 0)
    return true;
  const uint32_t since_last = millis() - this->last_tx_ms_;
  if (since_last >= MIN_TX_GAP_MS)
    return true;
  this->set_timeout(slot, MIN_TX_GAP_MS - since_last, std::move(retry));
  return false;
}

void ArgoWrem3Climate::transmit_state_() {
  // A deferred send re-enters here and builds the frame from the state
  // current at fire time — all climate calls of a burst (script/scene) that
  // fall inside the gap therefore collapse into one follow-up frame carrying
  // the final combined state, which is exactly right since every frame
  // transmits the full state anyway.
  if (!this->tx_ready_("tx_state", [this]() { this->transmit_state_(); }))
    return;

  this->ac_->setMessageType(argoIrMessageType_t::AC_CONTROL);
  this->ac_->setPower(this->mode != climate::CLIMATE_MODE_OFF);

  switch (this->mode) {
    case climate::CLIMATE_MODE_COOL:
      this->ac_->setMode(argoMode_t::COOL);
      break;
    case climate::CLIMATE_MODE_HEAT:
      this->ac_->setMode(argoMode_t::HEAT);
      break;
    case climate::CLIMATE_MODE_DRY:
      this->ac_->setMode(argoMode_t::DRY);
      break;
    case climate::CLIMATE_MODE_FAN_ONLY:
      this->ac_->setMode(argoMode_t::FAN);
      break;
    case climate::CLIMATE_MODE_AUTO:
    case climate::CLIMATE_MODE_HEAT_COOL:
      this->ac_->setMode(argoMode_t::AUTO);
      break;
    case climate::CLIMATE_MODE_OFF:
    default:
      // keep last mode; power flag turns the unit off
      break;
  }

  this->ac_->setTemp(static_cast<uint8_t>(roundf(this->target_temperature)));

  if (this->fan_mode.has_value()) {
    switch (*this->fan_mode) {
      case climate::CLIMATE_FAN_LOW:
        this->ac_->setFan(argoFan_t::FAN_LOWEST);
        break;
      case climate::CLIMATE_FAN_MEDIUM:
        this->ac_->setFan(argoFan_t::FAN_MEDIUM);
        break;
      case climate::CLIMATE_FAN_HIGH:
        this->ac_->setFan(argoFan_t::FAN_HIGHEST);
        break;
      case climate::CLIMATE_FAN_AUTO:
      default:
        this->ac_->setFan(argoFan_t::FAN_AUTO);
        break;
    }
  }

  bool boost = this->preset.has_value() && *this->preset == climate::CLIMATE_PRESET_BOOST;
  bool eco = this->preset.has_value() && *this->preset == climate::CLIMATE_PRESET_ECO;
  this->ac_->setMax(boost);
  this->ac_->setEco(eco);

  // Always keep the unit's status LED on — the protocol sends the light flag
  // with every frame and the library default (off) would switch the LED off.
  this->ac_->setLight(true);

  this->ac_->setiFeel(this->ifeel_);
  if (this->sensor_ != nullptr && !std::isnan(this->current_temperature)) {
    this->ac_->setSensorTemp(static_cast<uint8_t>(roundf(this->current_temperature)));
  }

  ESP_LOGI(TAG, "Sending AC_CONTROL: %s", this->ac_->toString().c_str());
  this->send_frame_();
}

void ArgoWrem3Climate::send_frame_() {
  const uint8_t *state = this->ac_->getRaw();  // also fixes up the checksum
  uint16_t nbytes = this->ac_->getRawByteLength();

  this->last_tx_ms_ = millis();
  if (nbytes <= sizeof(TxRecord::bytes)) {
    TxRecord &rec = this->tx_history_[this->tx_history_next_];
    memcpy(rec.bytes, state, nbytes);
    rec.len = nbytes;
    rec.ms = this->last_tx_ms_;
    this->tx_history_next_ = (this->tx_history_next_ + 1) % (sizeof(this->tx_history_) / sizeof(this->tx_history_[0]));
  }

  auto call = this->transmitter_->transmit();
  auto *data = call.get_data();
  data->set_carrier_frequency(ARGO_FREQUENCY);
  data->reserve(2 + nbytes * 8 * 2 + 1);
  data->item(ARGO_HDR_MARK, ARGO_HDR_SPACE);
  for (uint16_t i = 0; i < nbytes; i++) {
    for (uint8_t bit = 0; bit < 8; bit++) {  // LSB first
      if (state[i] & (1 << bit)) {
        data->item(ARGO_BIT_MARK, ARGO_ONE_SPACE);
      } else {
        data->item(ARGO_BIT_MARK, ARGO_ZERO_SPACE);
      }
    }
  }
  data->mark(ARGO_BIT_MARK);  // WREM-3 footer
  call.perform();
}

void ArgoWrem3Climate::send_ifeel_now() {
  if (this->sensor_ == nullptr || !this->sensor_->has_state()) {
    ESP_LOGW(TAG, "iFeel report skipped: no room temperature available");
    return;
  }
  if (!this->tx_ready_("tx_ifeel", [this]() { this->send_ifeel_now(); }))
    return;
  float temp = this->sensor_->state;
  this->ac_->setMessageType(argoIrMessageType_t::IFEEL_TEMP_REPORT);
  this->ac_->setSensorTemp(static_cast<uint8_t>(roundf(temp)));
  ESP_LOGI(TAG, "Sending iFeel report: %.1f °C", temp);
  this->send_frame_();
}

void ArgoWrem3Climate::send_config(uint8_t param, uint8_t value) {
  // Mirror the safety checks from IRac::argoWrem3_ConfigSet (P05/P06/P12 only).
  switch (param) {
    case 5:
      if (value > 1)
        return;
      break;
    case 6:
      if (value > 3)
        return;
      break;
    case 12:
      if (value < 30 || value > 99)
        return;
      break;
    default:
      ESP_LOGW(TAG, "Refusing to set unknown config param P%02u", param);
      return;
  }
  if (!this->tx_ready_("tx_config", [this, param, value]() { this->send_config(param, value); }))
    return;
  this->ac_->setMessageType(argoIrMessageType_t::CONFIG_PARAM_SET);
  this->ac_->setConfigEntry(param, value);
  ESP_LOGI(TAG, "Sending config frame: P%02u = %u", param, value);
  this->send_frame_();
}

bool ArgoWrem3Climate::on_receive(remote_base::RemoteReceiveData data) {
  uint8_t bytes[ARGO_MAX_BYTES];
  uint16_t nbytes = 0;
  // IR receiver modules are active-low; depending on the pin's inverted:
  // setting the capture arrives in either polarity — try both.
  if (!this->decode_frame_(data.get_raw_data(), false, bytes, &nbytes) &&
      !this->decode_frame_(data.get_raw_data(), true, bytes, &nbytes)) {
    return false;
  }

  if (!IRArgoAC_WREM3::isValidWrem3Message(bytes, nbytes * 8, true)) {
    ESP_LOGD(TAG, "Received Argo-like frame that is not a valid WREM-3 message (%u bytes)",
             nbytes);
    return false;
  }

  auto msg_type = IRArgoAC_WREM3::getMessageType(bytes, nbytes);
  if (msg_type == argoIrMessageType_t::AC_CONTROL) {
    if (this->is_own_echo_(bytes, nbytes)) {
      ESP_LOGD(TAG, "Received own AC_CONTROL echo (ignored)");
      return true;
    }
    ESP_LOGI(TAG, "Received AC_CONTROL frame from the original remote");
    // The real remote is the freshest source of truth — drop any pending
    // confirmation repeat so it cannot overwrite what was just set there.
    this->cancel_timeout("resend");
    this->publish_from_remote_(bytes, nbytes);
  } else {
    ESP_LOGD(TAG, "Received WREM-3 message type %u (ignored)", static_cast<unsigned>(msg_type));
  }
  return true;
}

bool ArgoWrem3Climate::decode_frame_(const remote_base::RawTimings &raw, bool invert,
                                     uint8_t *bytes, uint16_t *nbytes) {
  const int32_t sign = invert ? -1 : 1;
  const size_t n = raw.size();
  // Generous matching windows (receiver modules stretch marks by ~100 µs):
  auto is_mark = [&](size_t i, uint32_t min_us, uint32_t max_us) {
    int32_t v = raw[i] * sign;
    return v > 0 && (uint32_t) v >= min_us && (uint32_t) v <= max_us;
  };
  auto is_space = [&](size_t i, uint32_t min_us, uint32_t max_us) {
    int32_t v = raw[i] * sign;
    return v < 0 && (uint32_t) (-v) >= min_us && (uint32_t) (-v) <= max_us;
  };

  // Find the header: mark ~6400 followed by space ~3300.
  size_t i = 0;
  while (i + 1 < n && !(is_mark(i, 4800, 8500) && is_space(i + 1, 2300, 4500)))
    i++;
  if (i + 1 >= n)
    return false;
  i += 2;

  memset(bytes, 0, ARGO_MAX_BYTES);
  uint16_t bit = 0;
  const uint16_t max_bits = ARGO_MAX_BYTES * 8;
  while (i < n && bit < max_bits) {
    if (!is_mark(i, 150, 750))
      break;
    if (i + 1 >= n)
      break;  // trailing footer mark, capture ends here
    if (is_space(i + 1, 1400, 3200)) {
      bytes[bit / 8] |= 1 << (bit % 8);  // LSB first
    } else if (is_space(i + 1, 450, 1399)) {
      // zero bit
    } else {
      break;  // footer mark followed by the inter-frame gap
    }
    bit++;
    i += 2;
  }

  // Smallest WREM-3 frame is the 2-byte iFeel report; length must be whole bytes.
  if (bit < 16 || bit % 8 != 0)
    return false;
  *nbytes = bit / 8;
  return true;
}

bool ArgoWrem3Climate::is_own_echo_(const uint8_t *bytes, uint16_t nbytes) const {
  const uint32_t now = millis();
  for (const TxRecord &rec : this->tx_history_) {
    if (rec.len == 0 || rec.len != nbytes)
      continue;
    // An identical frame from the real remote outside this window is treated
    // as remote input again — worst case the repeat re-sends that same state.
    if (now - rec.ms > 1500)
      continue;
    if (memcmp(bytes, rec.bytes, nbytes) == 0)
      return true;
  }
  return false;
}

void ArgoWrem3Climate::publish_from_remote_(const uint8_t *state, uint16_t length) {
  IRArgoAC_WREM3 decoder(255);  // dummy pin — decode helper only, never sends
  decoder.setRaw(state, length);
  ESP_LOGI(TAG, "Remote state: %s", decoder.toString().c_str());

  if (!decoder.getPower()) {
    this->mode = climate::CLIMATE_MODE_OFF;
  } else {
    switch (decoder.getMode()) {
      case argoMode_t::COOL:
        this->mode = climate::CLIMATE_MODE_COOL;
        break;
      case argoMode_t::HEAT:
        this->mode = climate::CLIMATE_MODE_HEAT;
        break;
      case argoMode_t::DRY:
        // A unit without dry mode never sees DRY from its own remote; map it
        // to fan-only just in case so HA is not fed an unsupported mode.
        this->mode = this->supports_dry_ ? climate::CLIMATE_MODE_DRY
                                         : climate::CLIMATE_MODE_FAN_ONLY;
        break;
      case argoMode_t::FAN:
        this->mode = climate::CLIMATE_MODE_FAN_ONLY;
        break;
      case argoMode_t::AUTO:
      default:
        this->mode = climate::CLIMATE_MODE_HEAT_COOL;
        break;
    }
  }

  this->target_temperature = decoder.getTemp();

  switch (decoder.getFan()) {
    case argoFan_t::FAN_LOWEST:
    case argoFan_t::FAN_LOWER:
    case argoFan_t::FAN_LOW:
      this->fan_mode = climate::CLIMATE_FAN_LOW;
      break;
    case argoFan_t::FAN_MEDIUM:
      this->fan_mode = climate::CLIMATE_FAN_MEDIUM;
      break;
    case argoFan_t::FAN_HIGH:
    case argoFan_t::FAN_HIGHEST:
      this->fan_mode = climate::CLIMATE_FAN_HIGH;
      break;
    case argoFan_t::FAN_AUTO:
    default:
      this->fan_mode = climate::CLIMATE_FAN_AUTO;
      break;
  }

  if (decoder.getMax()) {
    this->preset = climate::CLIMATE_PRESET_BOOST;
  } else if (decoder.getEco()) {
    this->preset = climate::CLIMATE_PRESET_ECO;
  } else {
    this->preset = climate::CLIMATE_PRESET_NONE;
  }

  this->publish_state();
}

}  // namespace argo_wrem3
}  // namespace esphome
