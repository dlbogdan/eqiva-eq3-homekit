import { type CertificatesStatus, type CertificateType, type MqttConfig, type MiscConfig, type ApiResponse, type ActionsConfig, type ApiError, type ApiSuccess, type CaptivePortalConfig, type WiFiNetwork, CertTypeString } from '../types/api';
import { notifications } from '../stores/notifications.svelte.js';

/**
 * Parse a JSON response without hiding an empty or non-JSON body behind the
 * browser's generic "The string did not match the expected pattern." error.
 * One retry smooths over transient board-side OOM/connection hiccups.
 */
export async function fetchJson<T = unknown>(url: string, init?: RequestInit): Promise<T> {
  let lastError: unknown;
  for (let attempt = 0; attempt < 2; attempt++) {
    try {
      const response = await fetch(url, { cache: 'no-store', ...(init || {}) });
      const text = await response.text();
      if (!text.trim()) {
        throw new Error(`Empty response from ${url} (HTTP ${response.status})`);
      }
      let parsed: unknown;
      try {
        parsed = JSON.parse(text);
      } catch {
        throw new Error(`Invalid JSON response from ${url} (HTTP ${response.status})`);
      }
      if (response.status >= 500 && attempt === 0) {
        await new Promise((resolve) => setTimeout(resolve, 150));
        continue;
      }
      return parsed as T;
    } catch (error) {
      lastError = error;
      if (attempt === 0) {
        await new Promise((resolve) => setTimeout(resolve, 150));
        continue;
      }
      throw error;
    }
  }
  throw lastError instanceof Error ? lastError : new Error('Request failed');
}

export async function rebootDevice() {
  try {
    const response = await fetch(`/reboot_device`, {
      method: 'POST'
    });

    if (!response.ok) {
      // the reboot endpoint always sends success=true and message
      // we don't have an API error message to show
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function factoryReset() {
  try {
    const response = await fetch('/factory_reset', {
      method: 'POST',
      cache: 'no-store'
    });

    const result: ApiResponse = await response.json();
    if (!response.ok || !result.success) {
      notifications.addError('error' in result ? result.error : 'Factory reset failed');
      return;
    }
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function resetPairings() {
  try {
    const response = await fetch(`/reset_hk_pair`, {
      method: 'GET'
    });

    if (!response.ok) {
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function resetWifi() {
  try {
    const response = await fetch("/reset_wifi_cred", {
      method: 'POST',
      cache: 'no-store'
    });

    const result: ApiResponse = await response.json();
    if (!response.ok || !result.success) {
      notifications.addError('error' in result ? result.error : 'Wi-Fi reset failed');
      return;
    }
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function startConfigAP() {
  try {
    const response = await fetch("/start_config_ap", {
      method: 'GET'
    });

    if (!response.ok) {
      notifications.addError(`Request Failed`);
    }
    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to send request: ${message}`);
  }
}

export async function saveConfig<T = MqttConfig | MiscConfig | ActionsConfig>(type: string, data: Partial<T>): Promise<ApiResponse<T>> {
  try {
    const response = await fetch(`/config/save?type=${type}`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
      },
      body: JSON.stringify(data),
    });

    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to save ${type} config: ${errorData.error}`);
      return errorData;
    }

    const result : ApiSuccess = await response.json();
    notifications.addSuccess(result.message);
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to save ${type} config: ${message}`);
    return { success: false, error: message };
  }
}

// Certificate management endpoints
export async function uploadCertificate(type: CertificateType, content: string | ArrayBuffer): Promise<ApiResponse<undefined>> {
  try {
    const response = await fetch(`/certificates?type=${type}`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/x-pem-file',
      },
      body: content,
    });

    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to upload certificate ${CertTypeString[type]}: ${errorData.error}`);
      return errorData;
    }

    const result: ApiSuccess = await response.json();
    if (result.success) {
      notifications.addSuccess(result.message);
    } else {
      notifications.addError(result.message);
    }
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to upload certificate ${CertTypeString[type]}: ${message}`);
    return { success: false, error: message };
  }
}

export async function getCertificateStatus(): Promise<ApiResponse<CertificatesStatus>> {
  try {
    const response = await fetch(`/certificates`);
    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to get certificate status: ${errorData.error}`);
      return errorData;
    }
    const result: ApiResponse<CertificatesStatus> = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to get certificate status: ${message}`);
    return { success: false, error: message };
  }
}

export async function deleteCertificate(type: CertificateType): Promise<ApiResponse<undefined>> {
  try {
    const response = await fetch(`/certificates?type=${type}`, {
      method: 'DELETE',
    });

    if (!response.ok) {
      const errorData : ApiError = await response.json();
      notifications.addError(`Failed to delete certificate type '${CertTypeString[type]}': ${errorData.error}`);
      return errorData;
    }

    const result: ApiResponse<undefined> = await response.json();
    if (result.success) {
      notifications.addSuccess(result.message);
    } else {
      notifications.addError(`Failed to delete certificate type '${CertTypeString[type]}': ${result.error || 'Unknown error'}`);
    }
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    notifications.addError(`Failed to delete certificate type '${CertTypeString[type]}': ${message}`);
    return { success: false, error: message };
  }
}

export async function getCaptivePortalConfig(): Promise<ApiResponse<CaptivePortalConfig>> {
  try {
    const response = await fetch(`/captive_portal_config`);

    if (!response.ok) {
      const errorData: ApiError = await response.json();
      return errorData;
    }

    const result: ApiResponse<CaptivePortalConfig> = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    return { success: false, error: message };
  }
}

export async function saveCaptivePortalConfig(config: Partial<CaptivePortalConfig>): Promise<ApiResponse<{ ip_addr: string; ap_url?: string; registered?: boolean }>> {
  try {
    const response = await fetch(`/captive_portal_config`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
      },
      body: JSON.stringify(config),
    });

    if (!response.ok) {
      const errorData: ApiError = await response.json();
      return errorData;
    }

    const result: ApiSuccess = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    return { success: false, error: message };
  }
}

export async function scanWiFi(): Promise<ApiResponse<WiFiNetwork[]>> {
  try {
    const response = await fetch(`/wifi_scan`);

    if (!response.ok) {
      const errorData: ApiError = await response.json();
      return errorData;
    }

    const result: ApiResponse<WiFiNetwork[]> = await response.json();
    return result;
  } catch (error) {
    const message = error instanceof Error ? error.message : 'Unknown error occurred';
    return { success: false, error: message };
  }
}
