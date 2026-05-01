import argparse
import asyncio
import contextlib

from bleak import BleakClient, BleakScanner


TARGET_NAME = "MAI"
BLINK_CHAR_UUID = "d2ad3650-13a7-4161-a15a-3397fa5db18e"
IMU_CHAR_UUID = "aa190215-450e-415e-99dc-e519ecde3dd1"


async def find_device(name, address, timeout):
    if address:
        print(f"Scanning for BLE address {address}...")
        devices = await BleakScanner.discover(timeout=timeout)
        for device in devices:
            if device.address.upper() == address.upper():
                print(f"Found {device.name or '<unnamed>'} at {device.address}")
                return device

        print("Address was not seen in the scan; trying direct connect anyway.")
        return address

    print(f"Scanning for {name}...")
    device = await BleakScanner.find_device_by_name(name, timeout=timeout)
    if device is None:
        raise RuntimeError(f"Could not find BLE device named {name!r}")

    print(f"Found {device.name} at {device.address}")
    return device


async def list_services(client):
    services = client.services
    if not services:
        await client.get_services()
        services = client.services

    for service in services:
        print(f"Service: {service.uuid}")
        for char in service.characteristics:
            props = ", ".join(char.properties)
            print(f"  Char: {char.uuid} [{props}]")


async def listen_for_imu(client, seconds):
    if seconds <= 0:
        return

    def on_imu(sender, data):
        if len(data) >= 6:
            ax = int.from_bytes(data[0:2], "little", signed=True)
            ay = int.from_bytes(data[2:4], "little", signed=True)
            az = int.from_bytes(data[4:6], "little", signed=True)
            print(f"IMU from {sender}: ax={ax} ay={ay} az={az}")
        else:
            print(f"IMU from {sender}: {list(data)}")

    print(f"Listening for IMU notifications for {seconds:g}s...")
    await client.start_notify(IMU_CHAR_UUID, on_imu)
    try:
        await asyncio.sleep(seconds)
    finally:
        with contextlib.suppress(Exception):
            await client.stop_notify(IMU_CHAR_UUID)


async def connect_with_retries(device, timeout, attempts=3):
    last_error = None

    for attempt in range(1, attempts + 1):
        client = BleakClient(device, timeout=timeout)
        try:
            await client.connect()
            return client
        except Exception as exc:
            last_error = exc
            with contextlib.suppress(Exception):
                await client.disconnect()

            if "org.bluez.Error.InProgress" not in str(exc) or attempt == attempts:
                break

            print("BlueZ still has a connection in progress; retrying...")
            await asyncio.sleep(2)

    raise last_error


async def main():
    parser = argparse.ArgumentParser(description="Connect to the MAI PSoC BLE device.")
    parser.add_argument("--name", default=TARGET_NAME, help="BLE device name to scan for")
    parser.add_argument("--address", help="BLE address to connect to directly")
    parser.add_argument("--scan-timeout", type=float, default=10.0)
    parser.add_argument("--blink", type=int, help="Send one blink/beep byte, 1-255")
    parser.add_argument("--imu-seconds", type=float, default=0.0)
    args = parser.parse_args()

    device = await find_device(args.name, args.address, args.scan_timeout)

    client = await connect_with_retries(device, args.scan_timeout)
    try:
        print(f"Connected: {client.is_connected}")
        await list_services(client)

        if args.blink is not None:
            if not 0 <= args.blink <= 255:
                raise ValueError("--blink must fit in one byte")
            await client.write_gatt_char(BLINK_CHAR_UUID, bytes([args.blink]))
            print(f"Sent blink/beep byte: {args.blink}")

        await listen_for_imu(client, args.imu_seconds)
    finally:
        await client.disconnect()


if __name__ == "__main__":
    asyncio.run(main())
