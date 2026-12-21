import type { Notification, NotificationType } from "$lib/types/api";

let notificationId = 0;

class NotificationStore {
  notifications : Notification[] = $state([]);

  add(type : NotificationType, message : string, timeout? : number) {
    const id = (++notificationId).toString();
    const minimum = type === 'error' ? 12000 : type === 'warning' ? 8000 : 5000;
    const fallback = Math.max(minimum, Math.min(15000, message.length * 80));
    const duration = timeout ?? fallback;
    const notification : Notification = { id, type, message, timeout: duration };
    this.notifications.push(notification);

    if (duration > 0) {
      setTimeout(() => this.remove(id), duration);
    }
  }

  addSuccess(message : string, timeout? : number) {
    this.add('success', message, timeout);
  }

  addError(message : string, timeout? : number) {
    this.add('error', message, timeout);
  }

  addWarning(message : string, timeout? : number) {
    this.add('warning', message, timeout);
  }

  addInfo(message : string, timeout? : number) {
    this.add('info', message, timeout);
  }

  remove(id : string) {
    const index = this.notifications.findIndex(n => n.id === id);
    if (index !== -1) {
      this.notifications.splice(index, 1);
    }
  }

  reset() {
    this.notifications = [];
    notificationId = 0;
  }
}

export const notifications = new NotificationStore();
