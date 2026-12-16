package javax.bluetooth;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.FutureTask;

import javax.microedition.io.Connection;
import javax.microedition.io.StreamConnection;
import javax.microedition.io.StreamConnectionNotifier;

/** One admitted room. Only the VM thread touches handles and observes results. */
public final class VmBluetooth implements AutoCloseable {
    private static final int PENDING = -2;
    private final VirtualBluetooth room;
    private final ExecutorService workers = Executors.newCachedThreadPool();
    private final Map<Long, Job<?>> jobs = new HashMap<>();
    private final Map<Integer, Connection> handles = new HashMap<>();
    private final Map<Integer, InputStream> inputs = new HashMap<>();
    private final Map<Integer, OutputStream> outputs = new HashMap<>();
    private int next = 1;

    private static final class Job<T> extends FutureTask<T> {
        final int handle;
        Job(int handle, Callable<T> operation) {
            super(operation);
            this.handle = handle;
        }
    }

    public VmBluetooth(VirtualBluetooth room) {
        this.room = room;
    }

    // A guest invocation retries with the same key. Never enqueue its I/O twice.
    @SuppressWarnings("unchecked")
    private <T> T poll(long key, int handle, Callable<T> action) throws IOException {
        Job<?> task = jobs.get(key);
        if (task == null) {
            task = new Job<>(handle, action);
            jobs.put(key, task);
            workers.execute(task);
            return null;
        }
        if (!task.isDone()) return null;
        jobs.remove(key);
        try {
            return (T) task.get();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new IOException(e);
        } catch (ExecutionException e) {
            throw new IOException(e.getCause());
        }
    }

    public void cancel(long key) {
        Job<?> task = jobs.remove(key);
        if (task != null) task.cancel(true);
    }

    public String[] local() {
        return new String[]{room.address(), room.name()};
    }

    public int discoverable() {
        return room.discoverable();
    }

    public int visible(long thread, int mode) throws IOException {
        Boolean value = poll(thread, 0, () -> room.setDiscoverable(mode));
        return value == null ? PENDING : value ? 1 : 0;
    }

    public String[] discover(long job, String address, String[] uuids) throws IOException {
        return poll(job, 0, () -> {
            if (address == null) {
                List<RemoteDevice> devices = room.devices();
                String[] pairs = new String[2 * devices.size()];
                int i = 0;
                for (RemoteDevice d : devices) {
                    pairs[i++] = d.getBluetoothAddress();
                    pairs[i++] = d.getFriendlyName(false);
                }
                return pairs;
            }
            UUID[] filter = new UUID[uuids.length];
            for (int i = 0; i < filter.length; i++) filter[i] = new UUID(uuids[i], false);
            List<ServiceRecord> records = room.services(new RemoteDevice(address, ""), filter);
            String[] urls = new String[records.size()];
            for (int i = 0; i < urls.length; i++) urls[i] = records.get(i).getConnectionURL(0, false);
            return urls;
        });
    }

    private Connection connection(int id) throws IOException {
        Connection c = handles.get(id);
        if (c == null) throw new IOException("Bluetooth connection closed");
        return c;
    }

    public int open(long thread, int listener, String url) throws IOException {
        Connection server = listener == 0 ? null : connection(listener);
        Connection peer = poll(thread, listener, () -> {
            if (server == null) return room.open(url);
            if (server instanceof L2CAPConnectionNotifier)
                return ((L2CAPConnectionNotifier) server).acceptAndOpen();
            return ((StreamConnectionNotifier) server).acceptAndOpen();
        });
        if (peer == null) return PENDING;
        int id = next++;
        handles.put(id, peer);
        return id;
    }

    private InputStream input(int id, Connection c) throws IOException {
        InputStream in = inputs.get(id);
        if (in == null) {
            in = ((StreamConnection) c).openInputStream();
            inputs.put(id, in);
        }
        return in;
    }

    public int available(int id) throws IOException {
        Connection c = connection(id);
        if (c instanceof L2CAPConnection) return ((L2CAPConnection) c).ready() ? 1 : 0;
        return input(id, c).available();
    }

    public int mtu(int id, boolean receive) throws IOException {
        L2CAPConnection c = (L2CAPConnection) connection(id);
        return receive ? c.getReceiveMTU() : c.getTransmitMTU();
    }

    public int read(long thread, int id, byte[] data) throws IOException {
        Connection c = connection(id);
        if (c instanceof L2CAPConnection) {
            // The room already queues complete packets. Only this thread dequeues them.
            L2CAPConnection packets = (L2CAPConnection) c;
            return packets.ready() ? packets.receive(data) : PENDING;
        }
        InputStream in = input(id, c);
        byte[] result = poll(thread, id, () -> {
            int count = in.read(data);
            if (count < 0) return new byte[0];
            return java.util.Arrays.copyOf(data, count);
        });
        if (result == null) return PENDING;
        System.arraycopy(result, 0, data, 0, result.length);
        return result.length == 0 && data.length != 0 ? -1 : result.length;
    }

    public int write(long thread, int id, byte[] data) throws IOException {
        Connection c = connection(id);
        OutputStream stream;
        if (c instanceof StreamConnection) {
            if (!outputs.containsKey(id)) outputs.put(id, ((StreamConnection) c).openOutputStream());
            stream = outputs.get(id);
        } else stream = null;
        Integer count = poll(thread, id, () -> {
            if (stream == null) ((L2CAPConnection) c).send(data);
            else stream.write(data);
            return data.length;
        });
        return count == null ? PENDING : count;
    }

    public void release(int id) {
        Connection c = handles.remove(id);
        inputs.remove(id);
        outputs.remove(id);
        // The closed guest object will throw before its next port call.
        // Discard the outstanding result so it cannot reach a later invocation.
        jobs.values().removeIf(task -> {
            if (task.handle != id) return false;
            task.cancel(true);
            return true;
        });
        if (c != null) workers.execute(() -> {
            try { c.close(); } catch (IOException ignored) { }
        });
    }

    @Override public void close() {
        room.close();
        workers.shutdownNow();
        jobs.clear();
        handles.clear();
        inputs.clear();
        outputs.clear();
    }
}
