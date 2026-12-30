import json
import socket


class UE4SSBridge:
    def __init__(self, host="127.0.0.1", port=9000, timeout=5.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self.sock = None
        self._buffer = b""

    def connect(self):
        self.sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        self._buffer = b""

    def close(self):
        if self.sock:
            self.sock.close()
            self.sock = None

    def _send_line(self, obj):
        self.sock.sendall((json.dumps(obj) + "\n").encode("utf-8"))

    def _recv_line(self):
        while b"\n" not in self._buffer:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("UE4SS bridge closed the connection")
            self._buffer += chunk
        line, self._buffer = self._buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def call(self, cmd, **args):
        self._send_line({"cmd": cmd, "args": args})
        response = self._recv_line()
        if not response.get("ok", False):
            raise RuntimeError(response.get("error", "unknown error"))
        return response.get("data")

    def ping(self):
        return self.call("ping")

    def find_object(self, path):
        return self.call("find_object", path=path)

    def find_first_of(self, class_name):
        return self.call("find_first_of", class_name=class_name)

    def find_all_of(self, class_name):
        return self.call("find_all_of", class_name=class_name)

    def get_property(self, obj_handle, name):
        return self.call("get_property", object=obj_handle, name=name)

    def set_property(self, obj_handle, name, value):
        return self.call("set_property", object=obj_handle, name=name, value=value)

    def call_function(self, obj_handle, function, **params):
        return self.call("call_function", object=obj_handle, function=function, params=params)


if __name__ == "__main__":
    bridge = UE4SSBridge()
    bridge.connect()
    try:
        print(bridge.ping())
        pc = bridge.find_first_of("PlayerController")
        print("PlayerController:", pc)
    finally:
        bridge.close()