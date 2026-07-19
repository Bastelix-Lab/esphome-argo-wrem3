import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate, remote_base, sensor
from esphome.const import CONF_SENSOR

CODEOWNERS = ["@Bastelix-Lab"]
DEPENDENCIES = ["remote_transmitter"]
AUTO_LOAD = ["sensor", "remote_base"]

argo_wrem3_ns = cg.esphome_ns.namespace("argo_wrem3")
ArgoWrem3Climate = argo_wrem3_ns.class_(
    "ArgoWrem3Climate",
    climate.Climate,
    cg.Component,
    remote_base.RemoteReceiverListener,
    remote_base.RemoteTransmittable,
)

CONF_IFEEL = "ifeel"
CONF_IFEEL_INTERVAL = "ifeel_interval"
CONF_SUPPORTS_HEAT = "supports_heat"
CONF_SUPPORTS_DRY = "supports_dry"
CONF_RESEND_DELAY = "resend_delay"

CONFIG_SCHEMA = (
    climate.climate_schema(ArgoWrem3Climate)
    .extend(
        {
            cv.Optional(remote_base.CONF_RECEIVER_ID): cv.use_id(
                remote_base.RemoteReceiverBase
            ),
            cv.Optional(CONF_SENSOR): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_IFEEL, default=False): cv.boolean,
            cv.Optional(
                CONF_IFEEL_INTERVAL, default="150s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_SUPPORTS_HEAT, default=False): cv.boolean,
            cv.Optional(CONF_SUPPORTS_DRY, default=False): cv.boolean,
            cv.Optional(
                CONF_RESEND_DELAY, default="4s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(remote_base.REMOTE_TRANSMITTABLE_SCHEMA)
)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    await remote_base.register_transmittable(var, config)
    if remote_base.CONF_RECEIVER_ID in config:
        await remote_base.register_listener(var, config)

    if CONF_SENSOR in config:
        sens = await cg.get_variable(config[CONF_SENSOR])
        cg.add(var.set_sensor(sens))
    cg.add(var.set_ifeel(config[CONF_IFEEL]))
    cg.add(var.set_ifeel_interval(config[CONF_IFEEL_INTERVAL]))
    cg.add(var.set_supports_heat(config[CONF_SUPPORTS_HEAT]))
    cg.add(var.set_supports_dry(config[CONF_SUPPORTS_DRY]))
    cg.add(var.set_resend_delay(config[CONF_RESEND_DELAY]))

    # v2.9.0 (Jan 2026) is the first release with ESP32 Arduino core 3.x support
    # (the timer API changed; v2.8.6 from 2023 does not build on core 3.x).
    # The library is only used to encode/decode Argo frames on the byte level;
    # all IR I/O goes through ESPHome's RMT-backed remote_transmitter/receiver.
    cg.add_library("crankyoldgit/IRremoteESP8266", "2.9.0")
    cg.add_build_flag("-D_IR_ENABLE_DEFAULT_=false")
    cg.add_build_flag("-DSEND_ARGO=true")
    cg.add_build_flag("-DDECODE_ARGO=true")
