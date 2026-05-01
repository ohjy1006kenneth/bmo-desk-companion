import asyncio
from bleak import BleakClient

# Replace this with your PSoC6 BLE address
ADDRESS = "75:C2:66:12:A7:C4"

# UUID for the number_of_blinks characteristic
NUM_BLINKS_CHAR_UUID = "d2ad3650-13a7-4161-a15a-3397fa5db18e"

async def main():
    async with BleakClient(ADDRESS) as client:
        connected = client.is_connected
        print(f"Connected: {connected}")

        # Access services (no await)
        services = client.services
        if not services:
            # force refresh
            await client.get_services()
            services = client.services

        for service in services:
            print(f"Service: {service.uuid}")
            for char in service.characteristics:
                print(f"  Char: {char.uuid}, properties: {char.properties}")
        
        if connected:
            # Number of blinks to send
            number_of_blinks = 7  # example: blink 7 times
            blink_bytes = bytes([number_of_blinks])  # convert to 1-byte

            # Write to the characteristic
            await client.write_gatt_char(NUM_BLINKS_CHAR_UUID, blink_bytes)
            print(f"Sent {number_of_blinks} blinks to the PSoC6")

        

asyncio.run(main())