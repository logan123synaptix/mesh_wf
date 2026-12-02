#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* No default Wi-Fi network and no default broker host (docs/SPLC_Net_Recovery_Design.md, D1/D2): both
 * come from App Studio and are kept in Flash. What stays is only filler used by sx_mqtt.c when the
 * App's broker leaves the client id empty (client id) and the bring-up message. */
#define BROKER_DEFAULT_DEVICEID     "3c2301075b33499f89975e8eafb2cd99"
#define MQTT_CLIENT_ID              BROKER_DEFAULT_DEVICEID
#define DEFAULT_TOPIC               "SynaptixSDK/X.LINKW44/data"
#define DEFAULT_MESSAGE             "Hello from SynaptixSDK/X.LINKW44"

#endif