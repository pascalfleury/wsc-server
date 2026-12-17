/* In place of EtcPal's os_uuid.c for Linux. */
#include "etcpal/uuid.h"

etcpal_error_t etcpal_generate_v1_uuid(EtcPalUuid* uuid)
{
  (void)uuid;
  return kEtcPalErrNotImpl;
}

etcpal_error_t etcpal_generate_v4_uuid(EtcPalUuid* uuid)
{
  (void)uuid;
  return kEtcPalErrNotImpl;
}

etcpal_error_t etcpal_generate_os_preferred_uuid(EtcPalUuid* uuid)
{
  (void)uuid;
  return kEtcPalErrNotImpl;
}
