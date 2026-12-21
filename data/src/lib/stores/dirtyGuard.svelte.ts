/** Whether the page currently has unsaved changes that leaving would discard. */
export const dirtyGuard = $state<{ dirty: boolean }>({ dirty: false });

export function setPageDirty(value: boolean): void {
	dirtyGuard.dirty = value;
}
