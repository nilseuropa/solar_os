/* A direct message has two views on this device. Alice sends in her
 * conversation with Bob. Bob receives in his conversation with Alice.
 * SolarOS owns both histories and the outbox between them. */
#include "transport.h"

/* A real transport would use a network address here. The local transport
 * can use the persistent instance ID, which fits in one byte in ABI v1. */
static solar_os_messaging_address_t address(const local_instance_t *peer)
{
    return (solar_os_messaging_address_t){ .length = 1, .bytes = { (uint8_t)peer->id } };
}

int local_discover_peer(const local_instance_t *owner, const local_instance_t *peer)
{
    solar_os_contact_discovery_v1_t discovery = {
        .provider = owner->id,
        .address = address(peer),
        .display_name = peer->name,
        .capabilities = SOLAR_OS_ENDPOINT_CAP_DIRECT,
    };

    /* Leave existing names and trust decisions with Contacts. */
    solar_os_endpoint_t endpoint;
    int error = contacts->endpoint_find(owner->id, &discovery.address, &endpoint);
    if (error != SOLAR_OS_NATIVE_ERROR_NOT_FOUND) return error;
    return contacts->upsert_discovered(&discovery, false, NULL, NULL);
}

/* Both "messages query" and incoming delivery use Chat's normal thread. */
int local_open_direct(const local_instance_t *owner, const local_instance_t *peer,
                      solar_os_messaging_conversation_t *thread)
{
    solar_os_messaging_address_t target = address(peer);
    solar_os_endpoint_t endpoint;
    int error = contacts->endpoint_find(owner->id, &target, &endpoint);
    if (error) return error;
    if (endpoint.trust == SOLAR_OS_CONTACT_TRUST_BLOCKED) return SOLAR_OS_NATIVE_ERROR_PERMISSION;

    solar_os_conversation_id_t id;
    error = messages->open_contact(endpoint.contact_id, &id);
    if (!error) error = messages->conversation_get(id, thread);
    if (error) return error;

    /* A linked contact can prefer an endpoint on another transport. */
    if (thread->provider != owner->id || thread->endpoint_id != endpoint.id)
        return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    return SOLAR_OS_NATIVE_OK;
}

/* Bob may have been removed and replaced while a message was queued.
 * Match the original endpoint to the current peer by ID, even if a new
 * instance has the same display name. */
static bool matches_recipient(const local_instance_t *sender, const local_instance_t *recipient,
                              solar_os_conversation_id_t id, solar_os_endpoint_t *target)
{
    solar_os_messaging_conversation_t outgoing;
    if (!recipient->id || messages->conversation_get(id, &outgoing)) return false;
    if (outgoing.provider != sender->id || outgoing.kind != SOLAR_OS_CONVERSATION_DIRECT)
        return false;
    if (contacts->endpoint_get(outgoing.endpoint_id, target)) return false;
    return target->provider == sender->id && target->address.length == 1 &&
           target->address.bytes[0] == recipient->id;
}

void local_deliver(const local_instance_t *sender, const local_instance_t *recipient,
                   solar_os_messaging_outbound_t *out)
{
    /* Peek leaves the request queued. A disabled peer can reconnect later. */
    if (messages->outbox_peek(sender->id, out)) return;
    solar_os_endpoint_t target;
    if (!matches_recipient(sender, recipient, out->conversation_id, &target)) {
        messages->outbox_update(out->id, SOLAR_OS_DELIVERY_FAILED, "Local peer unavailable");
        return;
    }
    if (!recipient->enabled || recipient->retiring) return;

    /* Trust can change after enqueueing. One-time consent never overrides a block. */
    if (target.trust == SOLAR_OS_CONTACT_TRUST_BLOCKED ||
        (target.trust != SOLAR_OS_CONTACT_TRUST_TRUSTED && !out->allow_untrusted)) {
        messages->outbox_update(out->id, SOLAR_OS_DELIVERY_FAILED, "Check local contacts and trust");
        return;
    }

    /* Reverse the roles. Bob's endpoint for Alice has its own trust setting. */
    solar_os_messaging_conversation_t incoming;
    if (local_open_direct(recipient, sender, &incoming)) {
        messages->outbox_update(out->id, SOLAR_OS_DELIVERY_FAILED, "Check local contacts and trust");
        return;
    }

    /* out->id tracks this queue request. out->message_key identifies the
     * message, so SolarOS can recognize a retry in the receiving thread. */
    const solar_os_messaging_inbound_t message = {
        .provider = recipient->id,
        .conversation_key = incoming.provider_key,
        .conversation_kind = SOLAR_OS_CONVERSATION_DIRECT,
        .conversation_title = incoming.title,
        .contact_id = incoming.contact_id,
        .endpoint_id = incoming.endpoint_id,
        .security_flags = incoming.security_flags,
        .provider_message_key = out->message_key,
        .sender = sender->name,
        .body = out->body,
    };

    /* A cancelled request can disappear between peek and SENDING.
     * Here we can confirm delivery as soon as the receiver accepts it. */
    if (messages->outbox_update(out->id, SOLAR_OS_DELIVERY_SENDING, NULL)) return;
    int error = messages->publish_inbound(&message, NULL, NULL);
    if (error) messages->outbox_update(out->id, SOLAR_OS_DELIVERY_FAILED, "Local delivery failed");
    else messages->outbox_update(out->id, SOLAR_OS_DELIVERY_DELIVERED, NULL);
}
