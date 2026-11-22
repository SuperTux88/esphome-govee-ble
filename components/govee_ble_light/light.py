import esphome.codegen as cg
from esphome.components import ble_client, light
import esphome.config_validation as cv
from esphome.const import CONF_OUTPUT_ID

DEPENDENCIES = ["ble_client"]

govee_ble_light_ns = cg.esphome_ns.namespace("govee_ble_light")
GoveeBleLight = govee_ble_light_ns.class_(
    "GoveeBleLight", light.LightOutput, ble_client.BLEClientNode, cg.Component
)

CONFIG_SCHEMA = (
    light.light_schema(GoveeBleLight, light.LightType.BINARY)
    .extend(cv.COMPONENT_SCHEMA)
    .extend(ble_client.BLE_CLIENT_SCHEMA)
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await cg.register_component(var, config)
    await light.register_light(var, config)
    await ble_client.register_ble_node(var, config)
