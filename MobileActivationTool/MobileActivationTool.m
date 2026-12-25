#import <Foundation/Foundation.h>
#include <err.h>
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "private.h"

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:MobileActivationTool  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

enum {
    OPT_URL = 128,
    OPT_INSECURE,
};

@interface ActivationRequestRunner : NSObject <NSURLConnectionDelegate, NSURLConnectionDataDelegate> {
    NSMutableData *_data;
    NSError *_error;
    NSInteger _statusCode;
    bool _insecure;
    bool _finished;
    CFRunLoopRef _runLoop;
}

- (id)initWithInsecure:(bool)insecure;
- (bool)runRequest:(NSURLRequest *)request;
- (NSData *)data;
- (NSError *)error;
- (NSInteger)statusCode;

@end

@implementation ActivationRequestRunner

- (id)initWithInsecure:(bool)insecure
{
    self = [super init];
    if (!self)
        return nil;

    _data = [[NSMutableData alloc] init];
    _error = nil;
    _statusCode = 0;
    _insecure = insecure;
    _finished = false;
    _runLoop = CFRunLoopGetCurrent();
    return self;
}

- (NSData *)data
{
    return _data;
}

- (NSError *)error
{
    return _error;
}

- (NSInteger)statusCode
{
    return _statusCode;
}

- (bool)runRequest:(NSURLRequest *)request
{
    NSURLConnection *conn = [[NSURLConnection alloc] initWithRequest:request
                                                            delegate:self
                                                    startImmediately:NO];
    if (!conn)
        return false;

    [conn scheduleInRunLoop:[NSRunLoop currentRunLoop] forMode:NSDefaultRunLoopMode];
    [conn start];

    while (!_finished)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, true);

    return (_error == nil);
}

- (BOOL)connection:(NSURLConnection *)connection
    canAuthenticateAgainstProtectionSpace:(NSURLProtectionSpace *)protectionSpace
{
    (void)connection;
    return _insecure &&
           [[protectionSpace authenticationMethod]
               isEqualToString:NSURLAuthenticationMethodServerTrust] &&
           [protectionSpace serverTrust] != nullptr;
}

- (void)connection:(NSURLConnection *)connection
    didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge
{
    (void)connection;
    NSURLProtectionSpace *space = [challenge protectionSpace];
    if (_insecure &&
        [[space authenticationMethod] isEqualToString:NSURLAuthenticationMethodServerTrust] &&
        [space serverTrust] != nullptr) {
        NSURLCredential *cred = [NSURLCredential credentialForTrust:[space serverTrust]];
        [[challenge sender] useCredential:cred forAuthenticationChallenge:challenge];
        return;
    }
    [[challenge sender] performDefaultHandlingForAuthenticationChallenge:challenge];
}

- (void)connection:(NSURLConnection *)connection didReceiveResponse:(NSURLResponse *)response
{
    (void)connection;
    if ([response isKindOfClass:[NSHTTPURLResponse class]])
        _statusCode = [(NSHTTPURLResponse *)response statusCode];
}

- (void)connection:(NSURLConnection *)connection didReceiveData:(NSData *)data
{
    (void)connection;
    [_data appendData:data];
}

- (NSCachedURLResponse *)connection:(NSURLConnection *)connection
                  willCacheResponse:(NSCachedURLResponse *)cachedResponse
{
    (void)connection;
    (void)cachedResponse;
    return nil;
}

- (void)connection:(NSURLConnection *)connection didFailWithError:(NSError *)error
{
    (void)connection;
    _error = error;
    _finished = true;
    CFRunLoopStop(_runLoop);
}

- (void)connectionDidFinishLoading:(NSURLConnection *)connection
{
    (void)connection;
    _finished = true;
    CFRunLoopStop(_runLoop);
}

@end

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s [-insecure] [-url <url>]\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog);
}

static void apply_user_agent(NSMutableURLRequest *req)
{
    const char *suffix_cstr = sizeof("" PROJECT_VERSION) > 1
                                  ? " MobileActivation/" PROJECT_VERSION
                                  : " MobileActivation";
    NSString *suffix = [NSString stringWithUTF8String:suffix_cstr];
    NSString *existing = [req valueForHTTPHeaderField:@"User-Agent"];
    NSString *ua = ([existing length] > 0) ? [existing stringByAppendingString:suffix]
                                           : [suffix substringFromIndex:1];
    [req setValue:ua forHTTPHeaderField:@"User-Agent"];
}

static NSData *perform_request(NSMutableURLRequest *req, bool insecure, const char *label)
{
    [req setCachePolicy:NSURLRequestReloadIgnoringLocalCacheData];

    ActivationRequestRunner *runner = [[ActivationRequestRunner alloc] initWithInsecure:insecure];
    if (!runner)
        errx(EXIT_FAILURE, "failed to allocate request runner");

    if (![runner runRequest:req]) {
        NSString *desc = [[runner error] localizedDescription];
        errx(EXIT_FAILURE, "%s request failed: %s", label, desc ? [desc UTF8String] : "request failed");
    }

    NSInteger status = [runner statusCode];
    if (status < 200 || status >= 300)
        errx(EXIT_FAILURE, "%s HTTP error %ld", label, (long)status);

    return [runner data];
}

static NSURL *resolve_activation_url(bool insecure)
{
    NSError *mae_err = nil;
    NSMutableURLRequest *req = nil;
    uint32_t rc = MAECreateStorebagRequest(&req, &mae_err);
    if (rc != 0 || !req) {
        NSString *desc = [mae_err localizedDescription];
        errx(EXIT_FAILURE, "MAECreateStorebagRequest failed (0x%08x): %s", rc,
             desc ? [desc UTF8String] : "unknown error");
    }

    apply_user_agent(req);
    NSData *storebag = perform_request(req, insecure, "storebag");

    mae_err = nil;
    NSURL *url = MAEGetActivationURLFromStorebag(storebag, &mae_err);
    if (!url) {
        NSString *desc = [mae_err localizedDescription];
        errx(EXIT_FAILURE, "failed to get activation URL: %s",
             desc ? [desc UTF8String] : "missing URL in storebag");
    }

    return url;
}

int main(int argc, char **argv)
{
    const char *url_arg = nullptr;
    bool insecure = false;

    const struct option longopts[] = {
        {"url", required_argument, nullptr, OPT_URL},
        {"insecure", no_argument, nullptr, OPT_INSECURE},
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long_only(argc, argv, "+hv", longopts, nullptr)) != -1;) {
        switch (ch) {
        case OPT_URL:
            url_arg = optarg;
            break;
        case OPT_INSECURE:
            insecure = true;
            break;
        case 'v':
            fputs(version_string, stdout);
            return EXIT_SUCCESS;
        case 'h':
            usage(stdout);
            return EXIT_SUCCESS;
        default:
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    argc -= optind;
    argv += optind;

    if (argc != 0) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    @autoreleasepool {
        NSURL *activation_url = nil;
        if (url_arg) {
            NSString *s = [NSString stringWithUTF8String:url_arg];
            activation_url = s ? [NSURL URLWithString:s] : nil;
            if (!activation_url || ![activation_url scheme] || ![activation_url host])
                errx(EXIT_FAILURE, "invalid URL: %s", url_arg);
        } else {
            activation_url = resolve_activation_url(insecure);
        }

        NSError *mae_err = nil;
        NSMutableURLRequest *req = nil;
        uint32_t rc = MAECreateActivationRequest(nil, &req, &mae_err);
        if (rc != 0 || !req) {
            NSString *desc = [mae_err localizedDescription];
            errx(EXIT_FAILURE, "MAECreateActivationRequest failed (0x%08x): %s", rc,
                 desc ? [desc UTF8String] : "unknown error");
        }

        apply_user_agent(req);
        [req setURL:activation_url];

        NSData *response_data = perform_request(req, insecure, "activation");

        bool activated = false;
        mae_err = nil;
        rc = MAETryActivate(response_data, &activated, &mae_err);
        if (rc != 0) {
            NSString *desc = [mae_err localizedDescription];
            errx(EXIT_FAILURE, "MAETryActivate failed (0x%08x): %s", rc,
                 desc ? [desc UTF8String] : "unknown error");
        }

        puts(activated ? "Device activated." : "Device not activated.");
        return activated ? EXIT_SUCCESS : EXIT_FAILURE;
    }
}
