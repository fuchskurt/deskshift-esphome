"""Update of the firmware of the desk, which is stored in the ESP."""

from pathlib import Path
import struct
import zlib

import esphome.codegen as cg
from esphome.components import update
import esphome.config_validation as cv
from esphome.const import CONF_FILE, CONF_RAW_DATA_ID
from esphome.core import CORE, HexInt

from . import StandingDesk, standing_desk_ns

DEPENDENCIES = ["standing_desk"]

CONF_STANDING_DESK_ID = "standing_desk_id"

# File that `cargo binary` of DeskShift makes: a head, and the firmware.
HEAD = struct.Struct("<4s3BxII")
MAGIC = b"DSKU"
# Room for the firmware in the desk.
ROOM = 118 * 1024 - 8
DEFAULT_FILE = Path(__file__).parent / "firmware.update"

DeskUpdate = standing_desk_ns.class_("DeskUpdate", update.UpdateEntity, cg.Component)


def read_file(path):
    """Get the version and the content of a file."""
    data = Path(path).read_bytes()
    if len(data) <= HEAD.size:
        raise cv.Invalid(f"{path} is too short")
    magic, major, minor, patch, length, checksum = HEAD.unpack_from(data)
    firmware = data[HEAD.size :]
    if magic != MAGIC:
        raise cv.Invalid(f"{path} is not a firmware for the loader of the desk")
    if length != len(firmware) or length > ROOM or length % 8 or zlib.crc32(firmware) != checksum:
        raise cv.Invalid(f"{path} is damaged")
    return f"{major}.{minor}.{patch}", data


def validate_file(value):
    """Check the file while the configuration is read."""
    path = cv.file_(value)
    read_file(path)
    return path


def validate_default(config):
    """Check the file of the component if there is no other one."""
    if CONF_FILE not in config:
        read_file(DEFAULT_FILE)
    return config


CONFIG_SCHEMA = cv.All(
    update.update_schema(DeskUpdate, device_class="firmware")
    .extend(
        {
            cv.GenerateID(CONF_STANDING_DESK_ID): cv.use_id(StandingDesk),
            cv.GenerateID(CONF_RAW_DATA_ID): cv.declare_id(cg.uint8),
            cv.Optional(CONF_FILE): validate_file,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    validate_default,
)


async def to_code(config):
    var = await update.new_update(config)
    await cg.register_component(var, config)
    cg.add(var.set_desk(await cg.get_variable(config[CONF_STANDING_DESK_ID])))
    path = CORE.relative_config_path(config[CONF_FILE]) if CONF_FILE in config else DEFAULT_FILE
    version, data = read_file(path)
    array = cg.progmem_array(config[CONF_RAW_DATA_ID], [HexInt(byte) for byte in data])
    cg.add(var.set_file(array, len(data)))
    cg.add(var.set_version(version))
