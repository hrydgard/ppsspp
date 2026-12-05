#import <Foundation/Foundation.h>
#import <StoreKit/StoreKit.h>

#include "../ppsspp_config.h"

#if PPSSPP_PLATFORM(IOS_APP_STORE)

@interface IAPManager : NSObject <SKProductsRequestDelegate, SKPaymentTransactionObserver>

+ (instancetype)sharedIAPManager;

// These can be called from any thread.
- (void)buyGoldWithRequestID:(int)requestID;
- (void)restorePurchasesWithRequestID:(int)requestID;
- (BOOL)isGoldUnlocked;
// Gold's localized price, or nil until the App Store has told us.
- (NSString *)goldPrice;

// Main thread only.
- (void)updateIcon:(bool)force;

@end

#endif
