// Test-only implementation of the Redis commands used by the feedback endpoint.
export function redisFixture() {
  const hashes = new Map(), sorted = new Map(), strings = new Map();
  const liveEntry = key => {
    const entry = strings.get(key);
    if (!entry) return null;
    if (entry.expiresAt && entry.expiresAt <= Date.now()) { strings.delete(key); return null; }
    return entry;
  };
  return commands => commands.map(([command, key, ...args]) => {
    let result;
    if (command === 'HSET') { if (!hashes.has(key)) hashes.set(key, new Map()); hashes.get(key).set(args[0], args[1]); result = 1; }
    else if (command === 'HGET') result = hashes.get(key)?.get(args[0]) ?? null;
    else if (command === 'HMGET') result = args.map(field => hashes.get(key)?.get(field) ?? null);
    else if (command === 'HDEL') result = Number(hashes.get(key)?.delete(args[0]) || false);
    else if (command === 'ZADD') { if (!sorted.has(key)) sorted.set(key, new Map()); sorted.get(key).set(args[1], Number(args[0])); result = 1; }
    else if (command === 'ZREM') result = Number(sorted.get(key)?.delete(args[0]) || false);
    else if (command === 'ZCARD') result = sorted.get(key)?.size || 0;
    else if (command === 'ZRANGE') {
      const entries = [...(sorted.get(key) || [])].sort((a, b) => b[1] - a[1]);
      result = entries.slice(Number(args[0]), Number(args[1]) + 1).map(([id]) => id);
    } else if (command === 'SET') {
      if (liveEntry(key)) result = null;
      else { strings.set(key, { value: String(args[0]), expiresAt: Date.now() + Number(args[3]) * 1000 }); result = 'OK'; }
    } else if (command === 'GET') {
      result = liveEntry(key)?.value ?? null;
    } else if (command === 'INCR') {
      const cur = liveEntry(key);
      const next = (cur ? Number(cur.value) : 0) + 1;
      strings.set(key, { value: String(next), expiresAt: cur?.expiresAt || 0 });
      result = next;
    } else if (command === 'EXPIRE') {
      const cur = liveEntry(key);
      if (!cur) result = 0;
      else { cur.expiresAt = Date.now() + Number(args[0]) * 1000; result = 1; }
    } else throw new Error(`Unsupported fixture command: ${command}`);
    return { result };
  });
}
