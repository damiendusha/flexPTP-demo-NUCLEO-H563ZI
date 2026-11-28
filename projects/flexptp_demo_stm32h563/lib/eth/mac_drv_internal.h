#ifndef ETH_MAC_DRV_INTERNAL_H_
#define ETH_MAC_DRV_INTERNAL_H_

/* mac_drv.c's functions with external linkage that are not the driver's interface. On the
 * target each has its only caller in mac_drv.c; they are external for the host test rig, which
 * drives them directly. One declaration for the definition and the tests, kept out of mac_drv.h
 * so that the driver's public surface stays what it was. */

#include "mac_drv.h"

void ETHHW_ProcessTx(ETH_TypeDef *eth); // reclaim sent descriptors; from ETHHW_ISR()

#endif /* ETH_MAC_DRV_INTERNAL_H_ */
