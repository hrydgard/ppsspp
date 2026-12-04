#import "IAPManager.h"
#import <UIKit/UIKit.h>
#import "ViewController.h"
#include "Common/System/Request.h"
#include "Common/Log.h"

#include "../ppsspp_config.h"

#if PPSSPP_PLATFORM(IOS_APP_STORE)

// Only one operation can be in progress at once. All the state below is only touched on the main thread:
// requests come in from the render thread and are moved there, and StoreKit's callbacks are moved there too.
@implementation IAPManager {
#ifdef USE_IAP
	SKProduct *_goldProduct;
	// StoreKit doesn't keep the request alive, and its delegate is weak.
	SKProductsRequest *_productsRequest;
	// The pending request is a purchase waiting for the product.
	bool _buyWhenProductArrives;
	// The pending request is a purchase whose payment is in the queue.
	bool _paymentInFlight;
	// The pending request is a restore.
	bool _restoreInFlight;
	NSString *_goldPrice;  // Read from other threads, guarded by @synchronized(self).
#endif
	int _pendingRequestID;
}

+ (instancetype)sharedIAPManager {
	static IAPManager *shared = nil;
	static dispatch_once_t onceToken;
	dispatch_once(&onceToken, ^{
		shared = [[self alloc] init];
	});
	return shared;
}

- (instancetype)init {
	self = [super init];
#ifdef USE_IAP
	if (self) {
		[[SKPaymentQueue defaultQueue] addTransactionObserver:self];
		if (![self isGoldUnlocked]) {
			// Get the price ahead of time, for the buy button.
			dispatch_async(dispatch_get_main_queue(), ^{
				[self requestGoldProduct];
			});
		}
	}
#endif
	return self;
}

- (BOOL)isGoldUnlocked {
#ifdef USE_IAP
	return [[NSUserDefaults standardUserDefaults] boolForKey:@"isGold"];
#else
	return false;
#endif
}

- (NSString *)goldPrice {
#ifdef USE_IAP
	@synchronized (self) {
		return _goldPrice;
	}
#else
	return nil;
#endif
}

- (void)buyGoldWithRequestID:(int)requestID {
#ifdef USE_IAP
	dispatch_async(dispatch_get_main_queue(), ^{
		if (_pendingRequestID) {
			ERROR_LOG(Log::IAP, "A transaction is pending. Failing the new request.");
			g_requestManager.PostSystemFailure(requestID, (int)IAPFailure::BUSY);
			return;
		}
		if (![SKPaymentQueue canMakePayments]) {
			NSLog(@"[IAPManager] In-App Purchases are disabled (requestID: %d)", requestID);
			g_requestManager.PostSystemFailure(requestID, (int)IAPFailure::DISABLED);
			return;
		}
		NSLog(@"[IAPManager] Starting buy request (requestID: %d)", requestID);
		_pendingRequestID = requestID;
		if (_goldProduct) {
			[self addGoldPayment];
		} else {
			_buyWhenProductArrives = true;
			[self requestGoldProduct];
		}
	});
#else
	g_requestManager.PostSystemFailure(requestID, (int)IAPFailure::DISABLED);
#endif
}

- (void)restorePurchasesWithRequestID:(int)requestID {
#ifdef USE_IAP
	dispatch_async(dispatch_get_main_queue(), ^{
		if (_pendingRequestID) {
			ERROR_LOG(Log::IAP, "A transaction is pending. Failing the new request.");
			g_requestManager.PostSystemFailure(requestID, (int)IAPFailure::BUSY);
			return;
		}
		NSLog(@"Restoring purchases (id=%d)", requestID);
		_pendingRequestID = requestID;
		_restoreInFlight = true;
		// NOTE: This is deprecated, but StoreKit 2 is swift only. We'll keep using it until
		// there's a replacement.
		[[SKPaymentQueue defaultQueue] restoreCompletedTransactions];
	});
#else
	g_requestManager.PostSystemFailure(requestID, (int)IAPFailure::DISABLED);
#endif
}

#ifdef USE_IAP

- (void)resolvePendingWithSuccess {
	if (_pendingRequestID != 0) {
		g_requestManager.PostSystemSuccess(_pendingRequestID, "", 0);
	}
	[self clearPending];
}

- (void)resolvePendingWithFailure:(IAPFailure)reason {
	if (_pendingRequestID != 0) {
		g_requestManager.PostSystemFailure(_pendingRequestID, (int)reason);
	}
	[self clearPending];
}

- (void)clearPending {
	_pendingRequestID = 0;
	_buyWhenProductArrives = false;
	_paymentInFlight = false;
	_restoreInFlight = false;
}

static IAPFailure FailureFromError(NSError *error) {
	if ([error.domain isEqualToString:SKErrorDomain] && error.code == SKErrorPaymentCancelled) {
		return IAPFailure::CANCELLED;
	}
	return IAPFailure::OTHER;
}

- (void)requestGoldProduct {
	if (_productsRequest) {
		// Already on its way.
		return;
	}
	NSSet *productIds = [NSSet setWithObject:@"org.ppsspp.gold"];
	_productsRequest = [[SKProductsRequest alloc] initWithProductIdentifiers:productIds];
	_productsRequest.delegate = self;
	[_productsRequest start];
}

- (void)addGoldPayment {
	_paymentInFlight = true;
	SKPayment *payment = [SKPayment paymentWithProduct:_goldProduct];
	[[SKPaymentQueue defaultQueue] addPayment:payment];
}

- (void)paymentQueueRestoreCompletedTransactionsFinished:(SKPaymentQueue *)queue {
	NSLog(@"Restore completed successfully (requestID: %d)", _pendingRequestID);
	// If Gold was restored, updatedTransactions has already resolved the request. If there was
	// nothing to restore, we get here with it still pending, and the caller checks the Gold status.
	if (_restoreInFlight) {
		[self resolvePendingWithSuccess];
	}
}

- (void)paymentQueue:(SKPaymentQueue *)queue restoreCompletedTransactionsFailedWithError:(NSError *)error {
	NSLog(@"Restore failed (requestID: %d): %@", _pendingRequestID, error.localizedDescription);
	if (_restoreInFlight) {
		[self resolvePendingWithFailure:FailureFromError(error)];
	}
}

// May be called on a background thread.
- (void)productsRequest:(SKProductsRequest *)request didReceiveResponse:(SKProductsResponse *)response {
	dispatch_async(dispatch_get_main_queue(), ^{
		if (request != _productsRequest) {
			return;
		}
		_productsRequest = nil;

		SKProduct *product = response.products.firstObject;
		if (product) {
			_goldProduct = product;
			NSNumberFormatter *formatter = [[NSNumberFormatter alloc] init];
			formatter.numberStyle = NSNumberFormatterCurrencyStyle;
			formatter.locale = product.priceLocale;
			NSString *price = [formatter stringFromNumber:product.price];
			@synchronized (self) {
				_goldPrice = price;
			}
		} else {
			NSLog(@"[IAPManager] Gold product not found (invalid IDs: %@)", response.invalidProductIdentifiers);
		}

		if (_buyWhenProductArrives) {
			_buyWhenProductArrives = false;
			if (product) {
				[self addGoldPayment];
			} else {
				[self resolvePendingWithFailure:IAPFailure::OTHER];
			}
		}
	});
}

// SKRequestDelegate. May be called on a background thread.
- (void)request:(SKRequest *)request didFailWithError:(NSError *)error {
	NSLog(@"[IAPManager] Product request failed: %@", error.localizedDescription);
	dispatch_async(dispatch_get_main_queue(), ^{
		if (request != _productsRequest) {
			return;
		}
		_productsRequest = nil;
		if (_buyWhenProductArrives) {
			[self resolvePendingWithFailure:IAPFailure::OTHER];
		}
	});
}

- (void)paymentQueue:(SKPaymentQueue *)queue updatedTransactions:(NSArray<SKPaymentTransaction *> *)transactions {
	// The queue also delivers transactions we didn't ask for, like unfinished ones at startup, so only
	// resolve the pending request with the kind of transaction it's waiting for.
	for (SKPaymentTransaction *transaction in transactions) {
		switch (transaction.transactionState) {
			case SKPaymentTransactionStatePurchased:
			case SKPaymentTransactionStateRestored:
				NSLog(@"%@", transaction.transactionState == SKPaymentTransactionStatePurchased ? @"IAP Purchase" : @"IAP Restore");
				// Perform the unlock (updating the variable and switching the icon).
				[self unlockGold];
				[[SKPaymentQueue defaultQueue] finishTransaction:transaction];
				if (_paymentInFlight || _restoreInFlight) {
					[self resolvePendingWithSuccess];
				}
				break;
			case SKPaymentTransactionStateFailed:
				NSLog(@"[IAPManager] Purchase failed (requestID: %d): %@", _pendingRequestID, transaction.error.localizedDescription);
				[[SKPaymentQueue defaultQueue] finishTransaction:transaction];
				if (_paymentInFlight) {
					[self resolvePendingWithFailure:FailureFromError(transaction.error)];
				}
				break;
			case SKPaymentTransactionStateDeferred:
				// Ask to Buy: waiting for a parent's approval, which can take days. If it comes, the
				// transaction arrives as Purchased then and unlocks Gold without a pending request.
				NSLog(@"[IAPManager] Purchase deferred (requestID: %d)", _pendingRequestID);
				if (_paymentInFlight) {
					[self resolvePendingWithFailure:IAPFailure::DEFERRED];
				}
				break;
			default:
				break;
		}
	}
}

#endif

- (void)unlockGold {
#ifdef USE_IAP
	INFO_LOG(Log::UI, "Unlocking gold reward!");

	// Write to user defaults to store the status.
	[[NSUserDefaults standardUserDefaults] setBool:YES forKey:@"isGold"];
	[[NSUserDefaults standardUserDefaults] synchronize];

	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(4.0 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
		[self updateIcon:true];
	});

	NSLog(@"[IAPManager] Gold unlocked!");
#endif
}

static bool SafeStringEqual(NSString *a, NSString *b) {
    return (a == b) || [a isEqualToString:b];
}

- (void)updateIcon:(bool)force {
	NSString *desiredIcon = nil;
	if ([self isGoldUnlocked]) {
		desiredIcon = @"PPSSPPGold";
	}

	NSLog(@"updateIcon called with %@", desiredIcon);

	if (![UIApplication sharedApplication]) {
		NSLog(@"IAPManager: Application not initialized");
		return;
	}

	NSLog(@"Current icon name: %@", [[UIApplication sharedApplication] alternateIconName]);

	if (desiredIcon) {
		NSLog(@"IAPManager about to update icon to %@ (force=%d)", desiredIcon, (int)force);
	} else {
		NSLog(@"IAPManager about to reset the icon (force=%d)", (int)force);
	}

	if ([[UIApplication sharedApplication] supportsAlternateIcons]) {
		if (force || !SafeStringEqual([UIApplication sharedApplication].alternateIconName, desiredIcon)) {
			// Name not matching, do the update.
			[[UIApplication sharedApplication] setAlternateIconName:desiredIcon
												  completionHandler:^(NSError * _Nullable error) {
				if (error) {
					NSLog(@"[IAPManager] Failed to set Gold icon to %@: %@", desiredIcon, error.localizedDescription);
				} else {
					NSLog(@"Icon update succeeded.");
					NSLog(@"Current icon name: %@", [[UIApplication sharedApplication] alternateIconName]);
				}
			}];
			NSLog(@"Icon update to %@ dispatched, waiting for response.", desiredIcon);
		} else {
			NSLog(@"Icon is already correct: %@", desiredIcon);
		}
	} else {
		NSLog(@"Application doesn't support alternate icons.");
	}
}


#ifndef USE_IAP

- (void)productsRequest:(nonnull SKProductsRequest *)request didReceiveResponse:(nonnull SKProductsResponse *)response {
	NSLog(@"Ignoring [productsRequest]");
}

- (void)paymentQueue:(nonnull SKPaymentQueue *)queue updatedTransactions:(nonnull NSArray<SKPaymentTransaction *> *)transactions {
	NSLog(@"Ignoring [paymentQueue]");
}

#endif

@end

#endif
