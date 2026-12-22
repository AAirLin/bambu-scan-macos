#ifndef BS_PDO_LOCK_H
#define BS_PDO_LOCK_H
/* Wine-only driver: all PDO list users run in the same winedevice process.
 * On Wine 11 KeReleaseMutex doesn't release the underlying mutex when another
 * thread is waiting, stranding hub enumeration and the device request loop.
 * Use the same ntdll SRW primitive as Wine userspace. Never nest acquisitions;
 * PnP notification, IO completion and all USB transfers stay outside the lock. */
NTSYSAPI void NTAPI RtlAcquireSRWLockExclusive(void *);
NTSYSAPI void NTAPI RtlReleaseSRWLockExclusive(void *);
static void *pdo_lock;
static inline void lock(void) { RtlAcquireSRWLockExclusive(&pdo_lock); }
static inline void unlock(void) { RtlReleaseSRWLockExclusive(&pdo_lock); }
#endif
