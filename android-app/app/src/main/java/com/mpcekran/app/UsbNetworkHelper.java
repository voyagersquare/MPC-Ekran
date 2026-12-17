package com.mpcekran.app;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;

import java.io.IOException;
import java.net.HttpURLConnection;
import java.net.URL;

/**
 * Tracks the USB-C Ethernet network exposed by Akai MPC Sample (192.168.155.1).
 * By explicitly binding HTTP connections to the TRANSPORT_ETHERNET Network without
 * NET_CAPABILITY_INTERNET, MPC Ekran communicates over USB-C even while Wi-Fi
 * and mobile data stay enabled on Xiaomi HyperOS / Android.
 */
public final class UsbNetworkHelper {

    public interface Listener {
        void onUsbNetworkChanged(boolean available);
    }

    private final ConnectivityManager cm;
    private final Listener listener;
    private volatile Network usbNetwork;
    private ConnectivityManager.NetworkCallback callback;

    public UsbNetworkHelper(Context context, Listener listener) {
        this.cm = (ConnectivityManager) context.getSystemService(Context.CONNECTIVITY_SERVICE);
        this.listener = listener;
    }

    public void start() {
        if (cm == null || callback != null) return;

        // Check if an Ethernet network is already active
        for (Network n : cm.getAllNetworks()) {
            NetworkCapabilities caps = cm.getNetworkCapabilities(n);
            if (caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) {
                usbNetwork = n;
                break;
            }
        }

        NetworkRequest req = new NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_ETHERNET)
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                .build();

        callback = new ConnectivityManager.NetworkCallback() {
            @Override
            public void onAvailable(Network network) {
                usbNetwork = network;
                if (listener != null) listener.onUsbNetworkChanged(true);
            }

            @Override
            public void onLost(Network network) {
                if (network.equals(usbNetwork)) {
                    usbNetwork = null;
                    if (listener != null) listener.onUsbNetworkChanged(false);
                }
            }
        };

        try {
            cm.requestNetwork(req, callback);
        } catch (Exception ignored) {
            try {
                cm.registerNetworkCallback(req, callback);
            } catch (Exception ignored2) {
                callback = null;
            }
        }
    }

    public void stop() {
        if (cm != null && callback != null) {
            try {
                cm.unregisterNetworkCallback(callback);
            } catch (Exception ignored) {}
            callback = null;
        }
        usbNetwork = null;
    }

    public boolean hasUsbNetwork() {
        return usbNetwork != null;
    }

    public HttpURLConnection openConnection(String urlStr) throws IOException {
        URL url = new URL(urlStr);
        Network net = usbNetwork;
        if (net != null) {
            try {
                return (HttpURLConnection) net.openConnection(url);
            } catch (IOException ignored) {
                // Fall back to system routing below
            }
        }
        return (HttpURLConnection) url.openConnection();
    }
}
