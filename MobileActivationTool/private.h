#pragma once

#import <Foundation/Foundation.h>
#include <stdint.h>

#define MAE_STRONG __strong

extern uint32_t MAECreateActivationRequest(NSDictionary *options,
                                           NSMutableURLRequest *MAE_STRONG *request,
                                           NSError **error);
extern uint32_t MAECreateStorebagRequest(NSMutableURLRequest *MAE_STRONG *request, NSError **error);
extern NSURL *MAEGetActivationURLFromStorebag(NSData *storebagData, NSError **error);
extern uint32_t MAETryActivate(NSData *responseData, bool *activated, NSError **error);
