from esphome import automation
import esphome.codegen as cg
from esphome.components import binary_sensor, number, select, sensor, switch, text_sensor, uart
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TRIGGER_ID
import esphome.final_validate as fv

DEPENDENCIES = ["uart"]
AUTO_LOAD = ["binary_sensor", "number", "select", "sensor", "switch", "text_sensor"]

BAUD_RATE = 500000

standing_desk_ns = cg.esphome_ns.namespace("standing_desk")
StandingDesk = standing_desk_ns.class_("StandingDesk", cg.Component, uart.UARTDevice)
FaultTrigger = standing_desk_ns.class_(
    "FaultTrigger", automation.Trigger.template(cg.std_string)
)

OutcomeTrigger = standing_desk_ns.class_(
    "OutcomeTrigger", automation.Trigger.template(cg.std_string, cg.bool_)
)

CONF_HEIGHT_NUMBER = "height_number"
CONF_HEIGHT_SENSOR = "height_sensor"
CONF_ON_FAULT = "on_fault"
CONF_ON_OUTCOME = "on_outcome"
CONF_RX_BUFFER_SIZE = "rx_buffer_size"
CONF_STOP_ON_DISCONNECT = "stop_on_disconnect"
CONF_STREAM_INTERVAL = "stream_interval"

# Bytes that arrive while the ESP is busy elsewhere.
LEAST_RX_BUFFER = 1024

NUMBERS = {
    CONF_HEIGHT_NUMBER: "set_height_number",
    "lowest_number": "set_lowest_number",
    "highest_number": "set_highest_number",
    "speed_number": "set_speed_number",
    "descent_number": "set_descent_number",
}
TEXT_SENSORS = {
    "status_sensor": "set_status_sensor",
    "outcome_sensor": "set_outcome_sensor",
    "fault_sensor": "set_fault_sensor",
    "last_fault_sensor": "set_last_fault_sensor",
    "firmware_sensor": "set_firmware_sensor",
}
BINARY_SENSORS = {
    "connected_sensor": "set_connected_sensor",
    "homing_needed_sensor": "set_homing_needed_sensor",
    "hot_sensor": "set_hot_sensor",
    "slowed_sensor": "set_slowed_sensor",
    "problem_sensor": "set_problem_sensor",
}
PRESET_SENSORS = [f"m{i}_sensor" for i in range(1, 5)]
# Names of Metric in standing_desk.h.
METRICS = [
    "current_1",
    "current_2",
    "duty_1",
    "duty_2",
    "speed_1",
    "speed_2",
    "position_1",
    "position_2",
    "pressure_a",
    "pressure_b",
    "supply",
    "temperature",
    "worked_recently",
    "lift_wait",
    "uptime",
    "movements",
    "distance",
    "worked",
    "obstacles",
    "faults",
    "homings",
    "peak_current_1",
    "peak_current_2",
    "lowest_supply",
    "highest_temperature",
    "crooked",
    "frames",
    "damaged_frames",
]
CONF_METRICS = "metrics"
CONF_LOCK_SWITCH = "lock_switch"
CONF_SENSITIVITY_SELECT = "sensitivity_select"

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(StandingDesk),
            **{cv.Optional(key): cv.use_id(number.Number) for key in NUMBERS},
            **{cv.Optional(key): cv.use_id(text_sensor.TextSensor) for key in TEXT_SENSORS},
            **{cv.Optional(key): cv.use_id(binary_sensor.BinarySensor) for key in BINARY_SENSORS},
            **{cv.Optional(key): cv.use_id(sensor.Sensor) for key in PRESET_SENSORS},
            cv.Optional(CONF_HEIGHT_SENSOR): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_LOCK_SWITCH): cv.use_id(switch.Switch),
            cv.Optional(CONF_SENSITIVITY_SELECT): cv.use_id(select.Select),
            cv.Optional(CONF_METRICS, default={}): cv.Schema(
                {cv.Optional(key): cv.use_id(sensor.Sensor) for key in METRICS}
            ),
            cv.Optional(CONF_STOP_ON_DISCONNECT, default=True): cv.boolean,
            cv.Optional(CONF_STREAM_INTERVAL, default="1s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=50), max=cv.TimePeriod(milliseconds=60000)
                ),
            ),
            cv.Optional(CONF_ON_FAULT): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(FaultTrigger)}
            ),
            cv.Optional(CONF_ON_OUTCOME): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(OutcomeTrigger)}
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


def final_validate(config):
    uart.final_validate_device_schema(
        "standing_desk", baud_rate=BAUD_RATE, require_tx=True, require_rx=True
    )(config)
    for port in fv.full_config.get().get("uart", []):
        if port[CONF_ID] == config[uart.CONF_UART_ID] and port[CONF_RX_BUFFER_SIZE] < LEAST_RX_BUFFER:
            raise cv.Invalid(f"The uart needs a {CONF_RX_BUFFER_SIZE} of at least {LEAST_RX_BUFFER}")
    return config


FINAL_VALIDATE_SCHEMA = final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    for key, setter in {**NUMBERS, **TEXT_SENSORS, **BINARY_SENSORS}.items():
        if key in config:
            cg.add(getattr(var, setter)(await cg.get_variable(config[key])))
    for index, key in enumerate(PRESET_SENSORS):
        if key in config:
            cg.add(var.set_preset_sensor(index, await cg.get_variable(config[key])))
    if CONF_HEIGHT_SENSOR in config:
        cg.add(var.set_height_sensor(await cg.get_variable(config[CONF_HEIGHT_SENSOR])))
    if CONF_LOCK_SWITCH in config:
        cg.add(var.set_lock_switch(await cg.get_variable(config[CONF_LOCK_SWITCH])))
    if CONF_SENSITIVITY_SELECT in config:
        cg.add(var.set_sensitivity_select(await cg.get_variable(config[CONF_SENSITIVITY_SELECT])))
    for key in METRICS:
        if key in config[CONF_METRICS]:
            metric = cg.RawExpression(f"standing_desk::{key.upper()}")
            cg.add(var.set_metric(metric, await cg.get_variable(config[CONF_METRICS][key])))
    cg.add(var.set_stop_on_disconnect(config[CONF_STOP_ON_DISCONNECT]))
    cg.add(var.set_stream_interval(config[CONF_STREAM_INTERVAL]))

    for conf in config.get(CONF_ON_FAULT, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.std_string, "fault")], conf)
    for conf in config.get(CONF_ON_OUTCOME, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(cg.std_string, "outcome"), (cg.bool_, "is_refused")], conf
        )
