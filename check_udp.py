import socket

# Test UDP 3074
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(3)
try:
    s.sendto(b'test', ('45.80.228.61', 3074))
    print("Port 3074 (UDP): Packet sent successfully")
except Exception as e:
    print(f"Port 3074 (UDP): Error - {e}")

# Test TCP 3075
s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
s.settimeout(3)
result = s.connect_ex(('45.80.228.61', 3075))
s.close()
print(f"Port 3075 (TCP): {'OPEN' if result == 0 else 'CLOSED'}")

# Test TCP 8080
s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
s.settimeout(3)
result = s.connect_ex(('45.80.228.61', 8080))
s.close()
print(f"Port 8080 (TCP): {'OPEN' if result == 0 else 'CLOSED'}")