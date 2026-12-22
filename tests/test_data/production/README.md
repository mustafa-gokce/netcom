# Production samples

Constructed by `tools/msgpack_reference.py --production` from the documented layout of each project, never captured
from a running system. They show the shapes that production systems put into MessagePack (L142).

- `fluentd_forward.msgpack`: Fluentd Forward Protocol v1, Forward mode [tag, entries, option] with EventTime entries and
  the chunk option that asks for an ack.
- `signalr_invocation.msgpack`: ASP.NET Core SignalR MessagePack hub protocol, Invocation [1, headers, invocation id,
  target, arguments, stream ids], without the VarInt length that frames it on the wire.
- `tarantool_decimal.msgpack`: Tarantool, a tuple [id, name, price] with the price 12.34 as MP_DECIMAL, extension 1.
- `tarantool_uuid.msgpack`: Tarantool, a tuple [id, uuid] with MP_UUID, extension 2 of 16 bytes.
- `salt_job.msgpack`: Salt, the publication of a job from the master to its minions over ZeroMQ, its load in the clear
  form; a master encrypts the load with AES.
