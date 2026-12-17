/*
 * In place of RDMnet's DNS-SD backends, which need Avahi's client library or
 * Bonjour for Windows: the application finds the Broker and gives its address.
 * A scope without an address finds nothing, and a Broker is not announced.
 */
#include "rdmnet/disc/platform_api.h"

etcpal_error_t rdmnet_disc_platform_init(const RdmnetNetintConfig* netint_config)
{
  (void)netint_config;
  return kEtcPalErrOk;
}

void rdmnet_disc_platform_deinit(void)
{
}

void rdmnet_disc_platform_tick(void)
{
}

etcpal_error_t rdmnet_disc_platform_start_monitoring(RdmnetScopeMonitorRef* handle, int* platform_specific_error)
{
  (void)handle;
  (void)platform_specific_error;
  return kEtcPalErrOk;
}

void rdmnet_disc_platform_stop_monitoring(RdmnetScopeMonitorRef* handle)
{
  (void)handle;
}

etcpal_error_t rdmnet_disc_platform_register_broker(RdmnetBrokerRegisterRef* broker_ref, int* platform_specific_error)
{
  (void)broker_ref;
  (void)platform_specific_error;
  return kEtcPalErrOk;
}

void rdmnet_disc_platform_unregister_broker(rdmnet_registered_broker_t handle)
{
  (void)handle;
}

void discovered_broker_free_platform_resources(DiscoveredBroker* db)
{
  (void)db;
}
