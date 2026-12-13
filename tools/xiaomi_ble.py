"""The vendor's Bluetooth LE side in an image (docs/XIAOMI_BLE.md): all of it, or none of it.

CONFIG_XIAOMI_BLE puts a coordinator in front of the NimBLE functions the Matter SDK advertises
and registers its service with. The firmware verifier holds every image to this: with the option
each redirected function and each part of the coordinator is linked; without it none is, so that
Matter is the only user of Bluetooth LE, exactly as before.
"""
import re

OPTION = 'CONFIG_XIAOMI_BLE'
# The NimBLE functions main/CMakeLists.txt redirects to main/ble_coordinator.c.
WRAPPED = ('ble_gap_adv_start', 'ble_gap_adv_stop', 'ble_gap_adv_active', 'ble_gap_adv_set_data',
           'ble_gap_adv_rsp_set_data', 'ble_gatts_add_svcs')
# One function of each source file of the feature.
PARTS = ('ble_adv_arbitrate', 'ble_router_vendor_write', 'xiaomi_beacon_build',
         'xiaomi_ble_auth_write', 'xiaomi_ble_session_provider', 'xiaomi_ble_net_frame',
         'ble_coordinator_timer', 'ble_coordinator_port_init')
SOURCES = ('ble_coordinator.c', 'ble_coordinator_port.c', 'ble_adv_arbiter.c', 'ble_router.c',
           'xiaomi_beacon.c', 'xiaomi_ble_auth.c', 'xiaomi_ble_session.c', 'xiaomi_ble_net.c')
SYMBOLS = tuple('__wrap_' + name for name in WRAPPED) + PARTS


def enabled(config_text):
    return f'{OPTION}=y\n' in config_text


def cmake_problems(cmake_text):
    """The sources and the redirections are in main/CMakeLists.txt only under the option."""
    body = '\n'.join(line for line in cmake_text.splitlines() if not line.strip().startswith('#'))
    blocks = re.findall(r'if\(' + OPTION + r'\)(.*?)endif\(\)', body, re.DOTALL)
    inside = '\n'.join(blocks)
    outside = re.sub(r'if\(' + OPTION + r'\).*?endif\(\)', '', body, flags=re.DOTALL)
    problems = []
    for source in SOURCES:
        if f'"{source}"' not in inside:
            problems.append(f'{source} is not built under {OPTION}')
        if source in outside:
            problems.append(f'{source} is built without {OPTION}')
    match = re.search(r'foreach\(ble_symbol\s+([^)]*)\)\s*target_link_libraries\(\$\{COMPONENT_LIB\} INTERFACE '
                      r'"-Wl,--wrap=\$\{ble_symbol\}"\)', inside)
    found = tuple(match.group(1).split()) if match else ()
    if sorted(found) != sorted(WRAPPED):
        problems.append('main/CMakeLists.txt redirects ' + (' '.join(found) or 'nothing') +
                        f' under {OPTION}; the coordinator needs ' + ' '.join(WRAPPED))
    if 'ble_symbol' in outside or any(f'--wrap={name}' in body for name in WRAPPED):
        problems.append(f'a NimBLE function is redirected without {OPTION}')
    return problems


def link_problems(config_text, linked):
    """`linked` is the subset of SYMBOLS the linker kept."""
    if enabled(config_text):
        return [f'{name} is not linked although {OPTION} is on' for name in SYMBOLS if name not in linked]
    return [f'{name} is linked although {OPTION} is off' for name in SYMBOLS if name in linked]
