import sys
import random
import time
import serial


MIN_TEMPERATURE = -30.0
MAX_TEMPERATURE = 35.0

PORT_NAME = 'COM15'
BAUD_RATE = 9600

def init_temperature():
    return random.uniform(MIN_TEMPERATURE, MAX_TEMPERATURE)

def next_temperature(current_temp):
    change = random.uniform(-5.0, 5.0)
    new_temp = current_temp + change
    return max(MIN_TEMPERATURE, min(MAX_TEMPERATURE, new_temp))

def main():
    if len(sys.argv) < 2:
        print("Usage: python emulator.py <port_name>")
        sys.exit(1)

    port_name = sys.argv[1]
    temp = init_temperature()

    with serial.Serial(port_name, BAUD_RATE, timeout=1) as ser:
        print(f"Emulator started on {port_name}. Sending temperature data...")
        while True:
            temp = next_temperature(temp)

            msg = f"{temp:.1f}\n"
            ser.write(msg.encode('utf-8'))
            print(f"Sent: {msg.strip()}")

            time.sleep(1)

if __name__ == "__main__":
    try:
        main()
    except serial.SerialException as e:
        print(f"Serial error: {e}")
    except KeyboardInterrupt:
        print("\nEmulator stopped.")    
    

