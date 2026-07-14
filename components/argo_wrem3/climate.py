import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.components import climate, sensor
from esphome.const import CONF_ID, CONF_SENSOR

CODEOWNERS = ["@Bastelix-Lab"]

argo_wrem3_ns = cg.esphome_ns.namespace("argo_wrem3")
ArgoWrem3Climate = argo_wrem3_ns.class_(
    "ArgoWrem3Climate", climate.Climate, cg.Component
)

CONF_TRANSMITTER_PIN = "transmitter_pin"
CONF_RECEIVER_PIN = "receiver_pin"
CONF_IFEEL = "ifeel"
CONF_IFEEL_INTERVAL = "ifeel_interval"
CONF_SUPPORTS_HEAT = "supports_heat"

CONFIG_SCHEMA = climate.climate_schema(ArgoWrem3Climate).extend(
    {
        cv.Required(CONF_TRANSMITTER_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_RECEIVER_PIN): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_SENSOR): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_IFEEL, default=False): cv.boolean,
        cv.Optional(
            CONF_IFEEL_INTERVAL, default="150s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_SUPPORTS_HEAT, default=False): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)

    cg.add(var.set_transmitter_pin(config[CONF_TRANSMITTER_PIN]))
    if CONF_RECEIVER_PIN in config:
        cg.add(var.set_receiver_pin(config[CONF_RECEIVER_PIN]))
    if CONF_SENSOR in config:
        sens = await cg.get_variable(config[CONF_SENSOR])
        cg.add(var.set_sensor(sens))
    cg.add(var.set_ifeel(config[CONF_IFEEL]))
    cg.add(var.set_ifeel_interval(config[CONF_IFEEL_INTERVAL]))
    cg.add(var.set_supports_heat(config[CONF_SUPPORTS_HEAT]))

    # v2.8.6 (2023) predates the ESP32 Arduino core 3.x timer API; master has
    # the compatibility fixes. Pinned to a specific commit for reproducibility.
    cg.add_library(
        "IRremoteESP8266",
        None,
        "https://github.com/crankyoldgit/IRremoteESP8266.git#ab8a74d79d98d05874a944144c504db36e1f6584",
    )
    cg.add_build_flag("-D_IR_ENABLE_DEFAULT_=false")
    cg.add_build_flag("-DSEND_ARGO=true")
    cg.add_build_flag("-DDECODE_ARGO=true")
