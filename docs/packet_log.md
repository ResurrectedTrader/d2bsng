# Packet log (1.14d)

The dev console's **Packets** tab lists the game packets the 1.14d client receives and sends, each decoded into named fields or shown as bytes. It is on by default; `-nopacketlog` turns it off (no tab, no capture).

## Capture

`hooks/Intercepts.cpp` calls `packet_inspector::Capture` with every packet before any callback sees it (it returns at once with `-nopacketlog`): received packets from P3, where the client dispatches each queued packet (game thread), and sent ones from P4 inside `CLIENT_Send` (the sending thread). Both see one packet per call. Packets scripts send or inject are logged like any other.

`console/PacketInspector.cpp` keeps the last 10000 packets in a queue under a mutex. Each entry is decoded the first time something needs its text, and the line is cached.

## The tab

| Control | Effect |
|---|---|
| Server / Client | Show received / sent packets (both off at first). |
| Hex | Show every entry as bytes. |
| Hide handled | Show only packets no class decodes. |
| Log to console | Mirror shown packets to the `packets.inspector` log as they arrive. |
| History | How many packets the queue keeps. |
| Exclude / Include | Hex id lists, separated by spaces or commas: hide these; show only these (empty shows all). `0x67` matches both directions, `S0x67` only server->client, `C0x6d` only client->server (the prefix is case-insensitive). |
| Copy / Clear | Copy the shown lines; empty the queue. |

The default exclude list is `S0x00 S0x0c S0x18 S0x67 S0x68 S0x69 S0x6c S0x6d S0x8f S0x95 S0x96 C0x01 C0x03 C0x6d`: the most frequent packets of a one-hour 1.14d simulator game that say little (server keepalives, monster movement, modes and hits, vitals, walk verify, pong; client run, walk and ping). Together they were 53% of its packets.

Lines look like this:

```
[S->C] ItemAction[0x9c, 20](action=14, component=16, itemId=0x2, flags=Identified|InStore|StartItem|CompactSave|JustSaved, format=101, mode=InBelt, bodyLocation=None, grid=(0, 0), page=0, code=hp1)
[S->C] UnitWarp[0x15, 11](unitType=Player, unitId=0x1, position=(5343, 4253), reassign=true)
[S->C] [0x76,   6] 76 00 01 00 00 00
```

The last line is the Hex view, which is also how an unmapped or undecodable packet shows.

## Packet classes

`packets/` has one class per mapped id in `client/` and `server/`, deriving `Packet` (`packets/Packet.h`): `ID`, `NAME`, `SIZE` (or a `Size()` worked out while parsing), fields, `Deserialize` and `ToString`. `Packet::FromBytes` rejects a packet whose parse does not consume exactly `Size()` bytes, so a wrong layout shows as bytes, not wrong fields.

Layouts come from D2MOO's `D2PacketDef.h`, names from D2MOO's D2Game senders and handlers, or from the client's handlers in Game.exe where D2MOO has none. Every fixed-size class `static_assert`s its size against its D2MOO struct, and `Registry.cpp` checks every class against the game's 1.14d size tables (D2MOO's `gServerPacketSizeTable114d` / `gClientPacketSizeTable114d`). 1.14d numbers its system packets one higher than the 1.10f ids D2MOO's struct names use (`CreateGame` 0x67, `JoinGame` 0x68, `Ping` 0x6D, `GameLeft` 0xB0, `GameListEntry` 0xB2, `SystemError` 0xB4); the classes carry the 1.14d ids. Item packets 0x9C / 0x9D decode the head of the item bitstream (`packets/ItemHeader.cpp`); the bit-packed vitals 0x18 / 0x95 / 0x96 decode their fields; length-prefixed packets decode their fixed head and print the rest as bytes.

To add a packet: add `packets/{client,server}/<Name>Packet.h` following a neighbour, list it in `lod114d.vcxproj`, run `python scripts/gen_packet_registry.py` (CI runs it with `--check`), and build.

## Cost

With the tab idle a packet costs one mutex, one small allocation and a deque push: about 0.2 us in a one-virtual-hour simulator run (about 107000 packets), and the run's packet digests are the same with the log off. `-nopacketlog` leaves one atomic flag check per packet. Decoding (the drawn rows, Log to console, Hide handled) is about 1 us a packet.