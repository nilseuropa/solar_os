#pragma once

#include "solar_os_native_contacts_abi.h"
#include "solar_os_native_messages_abi.h"

/* One live instance, for example Alice. SolarOS passes its address back
 * as the instance argument to the callbacks registered in messaging_local.c. */
typedef struct {
    solar_os_messaging_provider_id_t id;
    char name[SOLAR_OS_CONTACT_NAME_MAX + 1];
    bool enabled, retiring;
} local_instance_t;

extern const solar_os_native_messages_api_v1_t *messages;
extern const solar_os_native_contacts_api_v1_t *contacts;

/* The provider holds its mutex while the transport uses these instances. */
int local_discover_peer(const local_instance_t *owner, const local_instance_t *peer);
int local_open_direct(const local_instance_t *owner, const local_instance_t *peer,
                      solar_os_messaging_conversation_t *thread);
void local_deliver(const local_instance_t *sender, const local_instance_t *recipient,
                   solar_os_messaging_outbound_t *out);
