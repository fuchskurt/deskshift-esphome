import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number, sensor, text_sensor, uart
from esphome.const import CONF_ID

DEPENDENCIES = ["uart"]
AUTO_LOAD = ["number", "sensor", "text_sensor"]

standing_desk_ns = cg.esphome_ns.namespace("standing_desk")
StandingDesk = standing_desk_ns.class_("StandingDesk", cg.Component, uart.UARTDevice)

CONF_HEIGHT_NUMBER = "height_number"
CONF_STATUS_SENSOR = "status_sensor"
CONF_OFFSET_UP_NUMBER = "offset_up_number"
CONF_OFFSET_DOWN_NUMBER = "offset_down_number"
CONF_MIN_HEIGHT_NUMBER = "min_height_number"
CONF_MAX_HEIGHT_NUMBER = "max_height_number"
CONF_PRESET_SENSORS = [f"m{i}_sensor" for i in range(1, 5)]

OPTIONAL_NUMBERS = [
    (CONF_OFFSET_UP_NUMBER, "set_offset_up_number"),
    (CONF_OFFSET_DOWN_NUMBER, "set_offset_down_number"),
    (CONF_MIN_HEIGHT_NUMBER, "set_min_height_number"),
    (CONF_MAX_HEIGHT_NUMBER, "set_max_height_number"),
]

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(StandingDesk),
            cv.Required(CONF_HEIGHT_NUMBER): cv.use_id(number.Number),
            cv.Optional(CONF_STATUS_SENSOR): cv.use_id(text_sensor.TextSensor),
            **{
                cv.Optional(key): cv.use_id(number.Number)
                for key, _ in OPTIONAL_NUMBERS
            },
            **{
                cv.Optional(key): cv.use_id(sensor.Sensor)
                for key in CONF_PRESET_SENSORS
            },
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    height_number = await cg.get_variable(config[CONF_HEIGHT_NUMBER])
    cg.add(var.set_height_number(height_number))

    if CONF_STATUS_SENSOR in config:
        status_sensor = await cg.get_variable(config[CONF_STATUS_SENSOR])
        cg.add(var.set_status_sensor(status_sensor))

    for key, setter in OPTIONAL_NUMBERS:
        if key in config:
            num = await cg.get_variable(config[key])
            cg.add(getattr(var, setter)(num))

    for index, key in enumerate(CONF_PRESET_SENSORS):
        if key in config:
            sens = await cg.get_variable(config[key])
            cg.add(var.set_preset_sensor(index, sens))
