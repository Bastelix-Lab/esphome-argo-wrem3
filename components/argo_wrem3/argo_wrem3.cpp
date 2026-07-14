#include "argo_wrem3.h"
#include "esphome/core/log.h"
#include "esphome/core/macros.h"
#include "esphome/core/version.h"

namespace esphome {
namespace argo_wrem3 {

static const char *const TAG = "argo_wrem3";

void ArgoWrem3Climate::setup() {
  this->ac_ = new IRArgoAC_WREM3(this->tx_pin_);  // NOLINT
  this->ac_->begin();

  if (this->has_rx_) {
    this->recv_ = new IRrecv(this->rx_pin_, 1024, 50, true);  // NOLINT
    this->recv_->enableIRIn();
  }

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

void ArgoWrem3Climate::loop() {
  if (this->recv_ != nullptr)
    this->handle_received_();
}

void ArgoWrem3Climate::dump_config() {
  ESP_LOGCONFIG(TAG, "Argo WREM-3 Climate:");
  ESP_LOGCONFIG(TAG, "  Transmitter pin: GPIO%u", this->tx_pin_);
  if (this->has_rx_) {
    ESP_LOGCONFIG(TAG, "  Receiver pin: GPIO%u (state sync enabled)", this->rx_pin_);
  } else {
    ESP_LOGCONFIG(TAG, "  Receiver: disabled");
  }
  ESP_LOGCONFIG(TAG, "  iFeel reports: %s (interval: %u ms)", YESNO(this->ifeel_),
                this->ifeel_interval_);
  ESP_LOGCONFIG(TAG, "  Heat mode: %s", YESNO(this->supports_heat_));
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
  // both. Heat is only offered for units that actually support it.
  if (this->supports_heat_) {
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL,
                                climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY,
                                climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_HEAT});
  } else {
    traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL,
                                climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY,
                                climate::CLIMATE_MODE_HEAT_COOL});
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
  this->publish_state();
}

void ArgoWrem3Climate::transmit_state_() {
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

  this->ac_->setiFeel(this->ifeel_);
  if (this->sensor_ != nullptr && !std::isnan(this->current_temperature)) {
    this->ac_->setSensorTemp(static_cast<uint8_t>(roundf(this->current_temperature)));
  }

  ESP_LOGD(TAG, "Sending AC_CONTROL: %s", this->ac_->toString().c_str());
  this->send_frame_();
}

void ArgoWrem3Climate::send_frame_() {
  // Pause the receiver while transmitting so we don't decode our own signal.
  if (this->recv_ != nullptr)
    this->recv_->disableIRIn();
  this->ac_->send();
  if (this->recv_ != nullptr)
    this->recv_->enableIRIn();
}

void ArgoWrem3Climate::send_ifeel_now() {
  if (this->sensor_ == nullptr || !this->sensor_->has_state()) {
    ESP_LOGW(TAG, "iFeel report skipped: no room temperature available");
    return;
  }
  float temp = this->sensor_->state;
  this->ac_->setMessageType(argoIrMessageType_t::IFEEL_TEMP_REPORT);
  this->ac_->setSensorTemp(static_cast<uint8_t>(roundf(temp)));
  ESP_LOGD(TAG, "Sending iFeel report: %.1f °C", temp);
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
  this->ac_->setMessageType(argoIrMessageType_t::CONFIG_PARAM_SET);
  this->ac_->setConfigEntry(param, value);
  ESP_LOGI(TAG, "Sending config frame: P%02u = %u", param, value);
  this->send_frame_();
}

void ArgoWrem3Climate::handle_received_() {
  if (!this->recv_->decode(&this->results_))
    return;

  if (this->results_.decode_type == decode_type_t::ARGO) {
    uint16_t nbytes = this->results_.bits / 8;
    if (IRArgoAC_WREM3::isValidWrem3Message(this->results_.state, this->results_.bits, true)) {
      auto msg_type = IRArgoAC_WREM3::getMessageType(this->results_.state, nbytes);
      if (msg_type == argoIrMessageType_t::AC_CONTROL) {
        ESP_LOGD(TAG, "Received AC_CONTROL from original remote");
        this->publish_from_remote_(this->results_.state, nbytes);
      } else {
        ESP_LOGD(TAG, "Received WREM-3 message type %u (ignored)",
                 static_cast<unsigned>(msg_type));
      }
    } else {
      ESP_LOGD(TAG, "Received ARGO frame that is not a valid WREM-3 message (WREM-2?)");
    }
  }

  this->recv_->resume();
}

void ArgoWrem3Climate::publish_from_remote_(const uint8_t *state, uint16_t length) {
  IRArgoAC_WREM3 decoder(this->tx_pin_);  // decode helper only, never sends
  decoder.setRaw(state, length);
  ESP_LOGD(TAG, "Remote state: %s", decoder.toString().c_str());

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
        this->mode = climate::CLIMATE_MODE_DRY;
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
