libneutrino_system_sources = [
	'boxdiscovery.cpp',
	'configure_network.cpp',
	'debug.cpp',
	'flashtool.cpp',
	'fsmounter.cpp',
	'games.cpp',
	'game_cover.cpp',
	'hddstat.cpp',
	'httptool.cpp',
	'lastchannel.cpp',
	'luaserver.cpp',
	'localize.cpp',
	'main_call.cpp',
	'zap_failure_analyzer.cpp',
	'helpers.cpp',
	'm3u.cpp',
	'mdb-tools.cpp',
	'netshares.cpp',
	'ping.cpp',
	'proc_tools.cpp',
	'recording_cover.cpp',
	'recording_marks.cpp',
	'recordings.cpp',
	'secrets.cpp',
	'series_timers.cpp',
	'settings.cpp',
	'slots.cpp',
	'stacktrace.cpp',
	'storage.cpp',
	'supportinfo.cpp',
	'sysload.cpp',
	'udev_hotplug.cpp',
	'setting_helpers.cpp',
	'wlan_client.cpp',
]
if get_option('network-backend') == 'networkd'
	libneutrino_system_sources += 'configure_network_networkd.cpp'
else
	libneutrino_system_sources += 'configure_network_ifupdown.cpp'
endif
if use_dbus
	libneutrino_system_sources += 'dbus_objects.cpp'
endif
if enable_iwd
	libneutrino_system_sources += 'iwd_client.cpp'
else
	libneutrino_system_sources += 'wpa_client.cpp'
endif
if enable_bluetooth
	libneutrino_system_sources += 'bluez_client.cpp'
endif
if enable_mpris
	libneutrino_system_sources += 'mpris.cpp'
endif
if enable_tray
	libneutrino_system_sources += 'trayicon.cpp'
endif
if enable_assistant
	libneutrino_system_sources += ['http_request.cpp', 'llm_client.cpp', 'mcp_client.cpp']
endif
if enable_assistant_voice
	libneutrino_system_sources += 'voice_input.cpp'
endif

libneutrino_system = static_library('neutrino_system',
	libneutrino_system_sources,
	include_directories : nt_inc,
	implicit_include_directories : false,
	dependencies : nt_deps,
)
