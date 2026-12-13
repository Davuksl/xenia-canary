import socket

def check_port(host, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(3)
    result = s.connect_ex((host, port))
    s.close()
    return result == 0

ports = [3074, 3075, 8080]
for port in ports:
    open = check_port('45.80.228.61', port)
    print(f"Port {port}: {'OPEN' if open else 'CLOSED/FILTERED'}")