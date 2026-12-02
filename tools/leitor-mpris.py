# Leitor MPRIS mínimo para ensaio: org.mpris.MediaPlayer2.nigorteste; regista os comandos.
# uso: python3 leitor-mpris.py REGISTO SEGUNDOS
import sys
from gi.repository import Gio, GLib
XML = """<node><interface name="org.mpris.MediaPlayer2.Player">
<method name="PlayPause"/><method name="Next"/><method name="Previous"/>
<property name="PlaybackStatus" type="s" access="read"/>
<property name="Metadata" type="a{sv}" access="read"/></interface></node>"""
state = {"status": "Playing", "track": 0}
titles = ["Noite em Lisboa", "Segunda faixa"]
import os
ART = os.environ.get("ART", "")  # capa opcional: file:///...
def call(conn, sender, path, iface, method, params, inv):
    if method == "PlayPause": state["status"] = "Paused" if state["status"] == "Playing" else "Playing"
    if method in ("Next", "Previous"): state["track"] = (state["track"] + 1) % 2
    open(sys.argv[1], "a").write(method + "\n")
    inv.return_value(None)
def get(conn, sender, path, iface, prop):
    if prop == "PlaybackStatus": return GLib.Variant("s", state["status"])
    return GLib.Variant("a{sv}", {"xesam:title": GLib.Variant("s", titles[state["track"]]),
                                  "xesam:artist": GLib.Variant("as", ["Fado Ensaio"]),
                                  **({"mpris:artUrl": GLib.Variant("s", ART)} if ART else {})})
bus = Gio.bus_get_sync(Gio.BusType.SESSION)
bus.register_object("/org/mpris/MediaPlayer2", Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], call, get, None)
Gio.bus_own_name_on_connection(bus, "org.mpris.MediaPlayer2.nigorteste", 0, None, None)
loop = GLib.MainLoop()
GLib.timeout_add_seconds(int(sys.argv[2]), loop.quit)
loop.run()
