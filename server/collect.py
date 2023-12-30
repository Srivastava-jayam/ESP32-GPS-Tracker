# Jayam Srivastava

import argparse
import json
import os
import sqlite3

import paho.mqtt.client as mqtt

COLUMNS = ("seq", "time", "lat", "lon", "alt", "speed", "course", "hdop", "sats")


def open_db(path):
    db = sqlite3.connect(path)
    db.execute(
        "CREATE TABLE IF NOT EXISTS readings (device TEXT, seq INTEGER, time INTEGER,"
        " lat REAL, lon REAL, alt REAL, speed REAL, course REAL, hdop REAL, sats INTEGER,"
        " PRIMARY KEY (device, seq, time))"
    )
    return db


def on_connect(client, db, flags, rc):
    print("connected" if rc == 0 else mqtt.connack_string(rc))
    if rc == 0:
        client.subscribe("gps/+", qos=1)


def on_message(client, db, msg):
    device = msg.topic.split("/", 1)[1]
    try:
        data = json.loads(msg.payload)
        row = [device] + [data[c] for c in COLUMNS]
    except (ValueError, KeyError, TypeError) as e:
        print(f"{device}: bad message, {e!r}")
        return

    cur = db.execute("INSERT OR IGNORE INTO readings VALUES (?,?,?,?,?,?,?,?,?,?)", row)
    db.commit()
    print(f"{device} #{data['seq']}" + ("" if cur.rowcount else " duplicate"))


def report(db):
    for (device,) in db.execute("SELECT DISTINCT device FROM readings").fetchall():
        rows = db.execute(
            "SELECT DISTINCT seq FROM readings WHERE device = ? ORDER BY seq", (device,)
        )
        seqs = [r[0] for r in rows]
        gaps = [(a + 1, b - 1) for a, b in zip(seqs, seqs[1:]) if b - a > 1]
        missing = sum(b - a + 1 for a, b in gaps)
        print(f"{device}: {len(seqs)} received, #{seqs[0]} to #{seqs[-1]}, {missing} missing")
        for a, b in gaps:
            print(f"  #{a}" if a == b else f"  #{a} to #{b}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="localhost")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--user")
    ap.add_argument("--db", default="readings.db")
    ap.add_argument("--report", action="store_true", help="list missing readings and exit")
    args = ap.parse_args()

    db = open_db(args.db)
    if args.report:
        report(db)
        return

    # a fixed id and a kept session let the broker hold messages while this is not running
    client = mqtt.Client("collector", clean_session=False, userdata=db)
    if args.user:
        client.username_pw_set(args.user, os.environ.get("MQTT_PASS"))
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(args.host, args.port)
    try:
        client.loop_forever()
    except KeyboardInterrupt:
        client.disconnect()


if __name__ == "__main__":
    main()
