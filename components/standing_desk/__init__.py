import esphome.codegen as cg
from esphome.components import number, sensor, text_sensor, uart
import esphome.config_validation as cv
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

# Optional entity references: config key -> (entity class, setter)
OPTIONAL_ENTITIES = {
    CONF_STATUS_SENSOR: (text_sensor.TextSensor, "set_status_sensor"),
    CONF_OFFSET_UP_NUMBER: (number.Number, "set_offset_up_number"),
    CONF_OFFSET_DOWN_NUMBER: (number.Number, "set_offset_down_number"),
    CONF_MIN_HEIGHT_NUMBER: (number.Number, "set_min_height_number"),
    CONF_MAX_HEIGHT_NUMBER: (number.Number, "set_max_height_number"),
}

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(StandingDesk),
            cv.Required(CONF_HEIGHT_NUMBER): cv.use_id(number.Number),
            **{
                cv.Optional(key): cv.use_id(cls)
                for key, (cls, _) in OPTIONAL_ENTITIES.items()
            },
            **{cv.Optional(key): cv.use_id(sensor.Sensor) for key in CONF_PRESET_SENSORS},
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "standing_desk", baud_rate=9600, require_tx=True, require_rx=True
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    cg.add(var.set_height_number(await cg.get_variable(config[CONF_HEIGHT_NUMBER])))

    for key, (_, setter) in OPTIONAL_ENTITIES.items():
        if key in config:
            cg.add(getattr(var, setter)(await cg.get_variable(config[key])))

    for index, key in enumerate(CONF_PRESET_SENSORS):
        if key in config:
            cg.add(var.set_preset_sensor(index, await cg.get_variable(config[key])))
