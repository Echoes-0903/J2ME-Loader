package javax.microedition.shell;

import androidx.annotation.Keep;

import javax.microedition.rms.RecordEnumeration;
import javax.microedition.rms.RecordStore;
import javax.microedition.rms.RecordStoreException;
import javax.microedition.rms.RecordStoreNotFoundException;

/** Short-lived transfer object. No Android store or file handle is part of a VM snapshot. */
@Keep
final class VmRms {
	final int nextId;
	final int version;
	final long modified;
	final int[] ids;
	final byte[][] records;

	private VmRms(RecordStore store) throws RecordStoreException {
		nextId = store.getNextRecordID();
		version = store.getVersion();
		modified = store.getLastModified();
		ids = new int[store.getNumRecords()];
		records = new byte[ids.length][];
		RecordEnumeration entries = store.enumerateRecords(null, null, false);
		try {
			for (int i = 0; i < ids.length; i++) {
				ids[i] = entries.nextRecordId();
				records[i] = store.getRecord(ids[i]);
			}
		} finally {
			entries.destroy();
		}
	}

	static VmRms read(String name, boolean create) throws RecordStoreException {
		RecordStore store;
		try {
			store = RecordStore.openRecordStore(name, create);
		} catch (RecordStoreNotFoundException missing) {
			return null;
		}
		try {
			return new VmRms(store);
		} finally {
			store.closeRecordStore();
		}
	}

	static long write(String name, int version, long modified, int id, byte[] data, boolean add)
			throws RecordStoreException {
		RecordStore store = RecordStore.openRecordStore(name, false);
		try {
			// A restored handle may refer to an older generation. Reopen to see newer disk data.
			if (store.getVersion() != version || store.getLastModified() != modified) {
				throw new RecordStoreException("Record store changed since snapshot");
			}
			if (add) {
				if (id != store.getNextRecordID()) throw new RecordStoreException("Record ID mismatch");
				store.addRecord(data, 0, data.length);
			} else if (data == null) {
				store.deleteRecord(id);
			} else {
				store.setRecord(id, data, 0, data.length);
			}
			return store.getLastModified();
		} finally {
			store.closeRecordStore();
		}
	}

	static boolean delete(String name) throws RecordStoreException {
		try {
			RecordStore.deleteRecordStore(name);
			return true;
		} catch (RecordStoreNotFoundException missing) {
			return false;
		}
	}

	static String[] list() {
		return RecordStore.listRecordStores();
	}
}
