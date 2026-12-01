#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LWIP_ASSERT_CORE_LOCKED() ((void)0)
typedef uint32_t ip_addr_t;
#define ip_addr_set_zero(address) (*(address) = 0U)
#define ip_addr_set_ip4_u32(address, value) (*(address) = (value))
#define ip_addr_cmp(a, b) (*(a) == *(b))

enum {
    SOLAR_OS_WIREGUARD_POLICY_FAIL_OPEN,
    SOLAR_OS_WIREGUARD_POLICY_FAIL_CLOSED,
};

struct netif { int unused; };

typedef struct {
    uint32_t dns;
    uint8_t dns_valid;
} wireguard_profile_store_t;

static struct {
    bool runtime_active;
    bool dns_overridden;
    bool uplink_dns_valid;
    bool full_tunnel;
    int policy;
    ip_addr_t saved_dns;
    ip_addr_t uplink_dns;
    struct netif *bound_netif;
    struct netif wg_netif;
    wireguard_profile_store_t summary;
} wireguard_service;

static struct netif wifi, modem;
static struct netif *default_netif;
static const struct netif *filter_netif;
static ip_addr_t resolver;

static const ip_addr_t *dns_getserver(unsigned index)
{
    assert(index == 0U);
    return &resolver;
}

static void dns_setserver(unsigned index, const ip_addr_t *address)
{
    assert(index == 0U);
    resolver = *address;
}

static void netif_set_default(struct netif *netif)
{
    default_netif = netif;
}

static void wireguard_filter_install(struct netif *netif)
{
    filter_netif = netif;
}

static void wireguard_filter_restore(void)
{
    filter_netif = NULL;
}

#include "wireguard_link_policy.inc"

int main(void)
{
    const ip_addr_t wifi_dns = 1U, modem_dns = 2U, tunnel_dns = 3U;
    resolver = wifi_dns;
    default_netif = &wifi;
    wireguard_service.bound_netif = &wifi;
    wireguard_service.policy = SOLAR_OS_WIREGUARD_POLICY_FAIL_OPEN;
    wireguard_service.summary = (wireguard_profile_store_t){.dns = tunnel_dns, .dns_valid = 1U};

    wireguard_apply_link_policy(true);
    assert(resolver == wifi_dns && !wireguard_service.dns_overridden);
    wireguard_service.runtime_active = true;
    wireguard_apply_link_policy(false);
    assert(resolver == wifi_dns && default_netif == &wifi);
    wireguard_apply_link_policy(true);
    assert(resolver == tunnel_dns && default_netif == &wifi && filter_netif == NULL);

    /* A network update can replace the lwIP resolver during an active tunnel. */
    resolver = modem_dns;
    wireguard_apply_link_policy(true);
    assert(resolver == tunnel_dns && wireguard_service.saved_dns == wifi_dns);
    wireguard_apply_link_policy(false);
    assert(resolver == wifi_dns && !wireguard_service.dns_overridden);

    default_netif = &modem;
    resolver = modem_dns;
    wireguard_service.bound_netif = &modem;
    wireguard_service.uplink_dns = modem_dns;
    wireguard_service.uplink_dns_valid = true;
    wireguard_apply_link_policy(true);
    assert(resolver == tunnel_dns && default_netif == &modem);
    wireguard_apply_link_policy(false);
    assert(resolver == modem_dns && default_netif == &modem);

    wireguard_service.policy = SOLAR_OS_WIREGUARD_POLICY_FAIL_CLOSED;
    wireguard_apply_link_policy(false);
    assert(resolver == tunnel_dns && filter_netif == &modem && default_netif == &modem);

    wireguard_service.full_tunnel = true;
    wireguard_apply_link_policy(false);
    assert(resolver == tunnel_dns && filter_netif == &modem && default_netif == &wireguard_service.wg_netif);
    wireguard_service.policy = SOLAR_OS_WIREGUARD_POLICY_FAIL_OPEN;
    wireguard_apply_link_policy(false);
    assert(resolver == modem_dns && filter_netif == NULL && default_netif == &modem);
    wireguard_apply_link_policy(true);
    assert(resolver == tunnel_dns && default_netif == &wireguard_service.wg_netif);
    wireguard_dns_restore();
    assert(resolver == modem_dns && !wireguard_service.dns_overridden);

    wireguard_service.full_tunnel = false;
    wireguard_service.summary.dns_valid = 0U;
    wireguard_apply_link_policy(true);
    assert(resolver == modem_dns && !wireguard_service.dns_overridden);
    return 0;
}
