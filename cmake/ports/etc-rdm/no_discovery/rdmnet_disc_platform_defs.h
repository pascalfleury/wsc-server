/* RDMnet's discovery without a DNS-SD service (no_discovery.c). */
#ifndef RDMNET_DISC_PLATFORM_DEFS_H_
#define RDMNET_DISC_PLATFORM_DEFS_H_

#define RDMNET_DISC_SERVICE_NAME_MAX_LENGTH 1

typedef struct RdmnetDiscoveredBrokerPlatformData
{
  int unused;
} RdmnetDiscoveredBrokerPlatformData;

typedef struct RdmnetScopeMonitorPlatformData
{
  int unused;
} RdmnetScopeMonitorPlatformData;

typedef struct RdmnetBrokerRegisterPlatformData
{
  int unused;
} RdmnetBrokerRegisterPlatformData;

#endif
