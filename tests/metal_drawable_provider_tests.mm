#import <QuartzCore/CAMetalLayer.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include "video/MetalDrawableProvider.h"
#include "../src/video/MetalDisplayLink.mm"
#include <bgfx/bgfx.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

@interface AsoDrawableProbeLayer : CAMetalLayer
@property(nonatomic) NSUInteger acquisitions;
@end
@implementation AsoDrawableProbeLayer
- (id<CAMetalDrawable>)nextDrawable {
  ++_acquisitions;
  return [super nextDrawable];
}
@end

@interface AsoPresentedProbe : NSObject
@property(nonatomic, strong) id<MTLTexture> texture;
@property(nonatomic, strong) CAMetalLayer *layer;
@property(nonatomic) CFTimeInterval presentedTime;
@property(nonatomic, copy) void (^handler)(id<MTLDrawable>);
@end
@implementation AsoPresentedProbe
- (void)addPresentedHandler:(void (^)(id<MTLDrawable>))handler { self.handler = handler; }
@end

@interface AsoUpdateProbe : NSObject
@property(nonatomic, strong) id<CAMetalDrawable> drawable;
@property(nonatomic) CFTimeInterval targetTimestamp;
@end
@implementation AsoUpdateProbe
@end

namespace {
void require(bool value, const char *message) {
  if (!value) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}
void *supplied = nullptr;
unsigned providerCalls = 0, presentationCalls = 0;
bool allowPresentation = true;
bool acquire(void *, void **drawable) {
  ++providerCalls;
  *drawable = supplied;
  return true;
}
bool present(void *, void *drawable) {
  require(drawable == supplied, "bgfx presents the provider's drawable");
  ++presentationCalls;
  return allowPresentation;
}
const video::MetalDrawableProvider provider{acquire, present};

IMP originalCommandBuffer = nullptr;
thread_local unsigned rejectAllocation = 0;
id<MTLCommandBuffer> allocateCommandBuffer(id queue, SEL selector) {
  if (rejectAllocation && --rejectAllocation == 0) return nil;
  using Allocate = id<MTLCommandBuffer> (*)(id, SEL);
  return reinterpret_cast<Allocate>(originalCommandBuffer)(queue, selector);
}

void renderWithShortage(id<MTLDevice> device, unsigned reject) {
  // Only fail the selected allocation on the single-threaded renderer.
  auto queue = [device newCommandQueue];
  auto method = class_getInstanceMethod(object_getClass(queue), @selector(commandBuffer));
  require(method != nullptr, "Metal queue exposes command buffer allocation");
  originalCommandBuffer = method_getImplementation(method);
  method_setImplementation(method, reinterpret_cast<IMP>(allocateCommandBuffer));
  rejectAllocation = reject;
  bgfx::touch(0);
  bgfx::frame();
  method_setImplementation(method, originalCommandBuffer);
  require(!rejectAllocation, "the requested Metal allocation was exercised");
}

void testCommandBufferShortage(id<MTLDevice> device) {
  // Each lost completion used to permanently consume a frame slot, even
  // with successful frames between failures. Exceed the three-slot limit.
  for (unsigned i = 0; i < 4; ++i) {
    const auto acquired = providerCalls;
    const auto presented = presentationCalls;
    renderWithShortage(device, 1);
    require(providerCalls == acquired && presentationCalls == presented,
            "a failed render allocation must skip drawable acquisition");
    renderWithShortage(device, 2);
    require(providerCalls == acquired + 1 && presentationCalls == presented,
            "a failed flip allocation must not signal presentation");
    bgfx::touch(0);
    bgfx::frame();
    require(providerCalls == acquired + 2 && presentationCalls == presented + 1,
            "an available command buffer resumes drawing after allocation failure");
  }
}
}

int main() {
  @autoreleasepool {
    auto *layer = [AsoDrawableProbeLayer new];
    bgfx::renderFrame();
    bgfx::Init init;
    init.type = bgfx::RendererType::Metal;
    init.fallback = false;
    init.platformData.nwh = (__bridge void *)layer;
    init.resolution.reset = BGFX_RESET_FLIP_AFTER_RENDER;
    init.resolution.width = 16;
    init.resolution.height = 16;
    require(bgfx::init(init), "native Metal initializes");
    bgfx::setViewRect(0, 0, 0, 16, 16);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x123456ff);
    asobmashowMetalSetDrawableProvider(&provider);
    bgfx::touch(0);
    bgfx::frame();
    require(providerCalls == 1 && layer.acquisitions == 0,
            "handled nil drawable must not fall back to nextDrawable");
    require(presentationCalls == 0, "missing drawable must not be presented");

    id<CAMetalDrawable> drawable = [layer nextDrawable];
    require(drawable != nil, "native layer supplies a drawable for handoff");
    supplied = (__bridge void *)drawable;
    const auto acquired = layer.acquisitions;
    allowPresentation = false;
    bgfx::touch(0);
    bgfx::frame();
    require(providerCalls == 2 && presentationCalls == 1 &&
                layer.acquisitions == acquired,
            "borrowed drawable is checked at presentation without reacquisition");
    testCommandBufferShortage(layer.device);
    const auto beforePresentation = providerCalls;
    const auto beforeSchedule = presentationCalls;
    allowPresentation = true;
    bgfx::touch(0);
    bgfx::frame();
    require(providerCalls == beforePresentation + 1 && presentationCalls == beforeSchedule + 1 &&
                layer.acquisitions == acquired,
            "valid borrowed provider drawable uses ordinary command-buffer presentation");
    supplied = nullptr;
    drawable = nil;

    asobmashowMetalSetDrawableProvider(nullptr);
    bgfx::touch(0);
    bgfx::frame();
    require(layer.acquisitions == acquired + 1,
            "removing provider restores native drawable acquisition");
    if (@available(macOS 14.0, iOS 17.0, *)) {
      std::vector<bool> attachmentChanges;
      unsigned displayStalls = 0;
      video::MetalDisplayLink link([&](bool attached) { attachmentChanges.push_back(attached); },
                                   [&] { ++displayStalls; });
      require(attachmentChanges.empty(), "inactive link leaves the fallback refresh clock alone");
      // White-box native fixture: use a real attached CAMetalDisplayLink and
      // real drawable, but seed the lease deterministically. No claim of native
      // callback delivery: a headless layer need not receive display updates.
      id<CAMetalDrawable> leased = [layer nextDrawable];
      require(leased != nil, "native drawable available before attaching link");
      auto &state = *video::current;
      bool active = true;
      auto *owner = &state;
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 7, [&] { return active; }) &&
                  state.link == nil && attachmentChanges.empty() && link.needsOrdinaryFrame(),
              "startup must present an ordinary frame before attaching the Metal link");
      auto *probe = [AsoPresentedProbe new];
      probe.layer = layer;
      probe.texture = leased.texture;
      require(video::shouldPresent((__bridge void *)layer, (__bridge void *)probe) &&
                  probe.handler != nil && !link.needsOrdinaryFrame(),
              "ordinary present installs one display observer without attaching a link");
      auto abandonedHandler = probe.handler;
      state.warmup->requestedAt = CACurrentMediaTime() - 2.0;
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 7, [&] { return active; }) &&
                  link.needsOrdinaryFrame(),
              "missing display callback must request a fresh ordinary frame without attaching");
      probe.presentedTime = 1.0;
      abandonedHandler((id<MTLDrawable>)probe);
      require(link.needsOrdinaryFrame(), "timed-out callback cannot unlock its replacement");
      probe.presentedTime = 0;
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      probe.handler((id<MTLDrawable>)probe);
      require(link.needsOrdinaryFrame(), "dropped frame cannot finish the display handoff");
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      auto staleHandler = probe.handler;
      link.pause();
      link.beginFrame((__bridge void *)layer, 120, 0, 8, [&] { return active; });
      probe.presentedTime = 1.0;
      staleHandler((id<MTLDrawable>)probe);
      require(link.needsOrdinaryFrame(), "old completion cannot unlock a new surface epoch");
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      require(state.link == nil, "submission alone does not attach the link");
      probe.handler((id<MTLDrawable>)probe);
      require(!link.needsOrdinaryFrame(), "displayed ordinary frame completes handoff");
      auto attachWithValidUpdate = [&](id<CAMetalDrawable> drawable, double delay = 0.0) {
        CFRunLoopTimerRef wake = CFRunLoopTimerCreateWithHandler(kCFAllocatorDefault,
            CFAbsoluteTimeGetCurrent() + delay, 0, 0, 0, ^(CFRunLoopTimerRef) {
          auto *validUpdate = [AsoUpdateProbe new];
          validUpdate.drawable = drawable;
          validUpdate.targetTimestamp = CACurrentMediaTime() + 1.0;
          auto *nativeLink = (CAMetalDisplayLink *)owner->link;
          [(AsoMetalDisplayLinkDelegate *)owner->delegate metalDisplayLink:nativeLink
              needsUpdate:(CAMetalDisplayLinkUpdate *)validUpdate];
        });
        CFRunLoopAddTimer(CFRunLoopGetCurrent(), wake, kCFRunLoopDefaultMode);
        const bool managed = link.beginFrame((__bridge void *)layer, 120, 0, 8,
                                             [&] { return active; });
        CFRunLoopTimerInvalidate(wake);
        CFRelease(wake);
        return managed;
      };
      const bool attached = attachWithValidUpdate(leased);
      require(attached && attachmentChanges == std::vector<bool>{true},
              "displayed ordinary frame permits native link attachment");
      const auto attachedAcquisitions = layer.acquisitions;
      const auto render = [] { bgfx::touch(0); bgfx::frame(); };
      require(!state.progress->stalled(CACurrentMediaTime() + 1.0),
              "a callback alone does not start the presentation timeout");
      renderWithShortage(layer.device, 1);
      require(!link.finishSubmission() && !state.progress->stalled(CACurrentMediaTime()) &&
                  state.progress->stalled(CACurrentMediaTime() + 1.0),
              "a failed render must start a bounded wait even before drawable acquisition");
      // A link attached between iterations still owns acquisition.
      link.endFrame();
      render();
      require(layer.acquisitions == attachedAcquisitions && !link.finishSubmission(),
              "attached idle lease must return handled nil without nextDrawable");
      state.generation = 7;
      state.isCurrent = [&] { return active; };
      state.frame.begin(7);
      require(state.frame.receive(10.0, 10.008), "synthetic fresh callback seeds lease");
      state.drawable = leased;
      render();
      require(link.finishSubmission() && layer.acquisitions == attachedAcquisitions,
              "accepted lease presents normally without reacquiring");
      render();
      require(layer.acquisitions == attachedAcquisitions,
              "consumed lease remains managed nil on repeated acquisition");
      link.endFrame();
      require(attachmentChanges == std::vector<bool>{true},
              "ending a frame retains Metal refresh ownership");
      render();
      require(layer.acquisitions == attachedAcquisitions && !link.finishSubmission(),
              "endFrame must preserve attached layer ownership");
      state.generation = 8;
      state.isCurrent = [&] { return active; };
      state.frame.begin(8);
      state.frame.receive(11.0, 11.008);
      state.drawable = leased;
      active = false;
      render();
      require(layer.acquisitions == attachedAcquisitions && !link.finishSubmission(),
              "lifecycle rejection must not fall through to nextDrawable");
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 8,
                               [] { return true; }, 1, true) && state.link == nil,
              "rotation detaches the link and keeps ordinary acquisition available");
      require(attachmentChanges == std::vector<bool>({true, false}),
              "detaching restores fallback refresh ownership");
      link.pause();
      require(attachmentChanges == std::vector<bool>({true, false}),
              "repeated pause does not rebuild the fallback clock");
      render();
      require(layer.acquisitions == attachedAcquisitions + 1,
              "pause detaches and restores ordinary acquisition");
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 8,
                               [] { return true; }, 2, false) && link.needsOrdinaryFrame(),
              "completed rotation requires a newly displayed ordinary frame");
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      staleHandler = probe.handler;
      layer.drawableSize = CGSizeMake(8, 16);
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 8,
                               [] { return true; }, 2, false),
              "new drawable extent starts another ordinary handoff");
      staleHandler((id<MTLDrawable>)probe);
      probe.handler = nil;
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      require(link.needsOrdinaryFrame() && probe.handler == nil,
              "old geometry cannot complete or register the new surface handoff");
      layer.drawableSize = CGSizeMake(16, 16);
      require(!link.beginFrame((__bridge void *)layer, 120, 75, 9, [] { return true; }),
              "unsupported cap selects timer fallback");
      render();
      require(layer.acquisitions == attachedAcquisitions + 2,
              "timer fallback leaves layer unmanaged");
      active = true;
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 8, [&] { return active; }) &&
                  link.needsOrdinaryFrame(), "new run requests a displayed ordinary frame");
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      probe.handler((id<MTLDrawable>)probe);
      require(attachWithValidUpdate(leased), "new run attaches with a compatible drawable");
      const auto beforeRejection = layer.acquisitions;
      // Keep the foreground, layer and settings stable while the link offers
      // only old-sized textures. Their timestamps are fresh on every callback.
      auto *oldSize = [AsoPresentedProbe new];
      oldSize.layer = layer;
      oldSize.texture = [layer.device newTextureWithDescriptor:
          [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:leased.texture.pixelFormat
              width:8 height:16 mipmapped:NO]];
      require(oldSize.texture != nil, "old-size Metal test texture allocated");
      auto *update = [AsoUpdateProbe new];
      update.drawable = (id<CAMetalDrawable>)oldSize;
      auto *nativeLink = (CAMetalDisplayLink *)state.link;
      auto *delegate = nativeLink.delegate;
      nativeLink.delegate = nil; // Drive the actual delegate only from the test timer.
      __block unsigned callbacks = 0;
      auto staleUpdates = CFRunLoopTimerCreateWithHandler(kCFAllocatorDefault,
          CFAbsoluteTimeGetCurrent(), 0.001, 0, 0, ^(CFRunLoopTimerRef) {
        ++callbacks;
        update.targetTimestamp = CACurrentMediaTime() + 0.016;
        [delegate metalDisplayLink:nativeLink needsUpdate:(CAMetalDisplayLinkUpdate *)update];
      });
      CFRunLoopAddTimer(CFRunLoopGetCurrent(), staleUpdates, kCFRunLoopDefaultMode);
      const double waitStarted = CACurrentMediaTime();
      const bool managed = link.beginFrame((__bridge void *)layer, 120, 0, 8, [] { return true; });
      CFRunLoopTimerInvalidate(staleUpdates);
      CFRelease(staleUpdates);
      require(callbacks > 0 && !managed && state.link == nil && state.retryAfter > waitStarted,
              "fresh callbacks with incompatible textures must time out to ordinary pacing");
      require(displayStalls == 0, "pauses and callback timeouts do not count as display loss");
      render();
      require(layer.acquisitions == beforeRejection + 1,
              "fallback must reacquire an ordinary drawable after rejected callbacks");

      state.retryAfter = 0; // Advance past the incompatible-drawable retry delay.
      require(!link.beginFrame((__bridge void *)layer, 120, 0, 8, [] { return true; }),
              "retry starts with ordinary presentation");
      probe.presentedTime = CACurrentMediaTime();
      video::shouldPresent((__bridge void *)layer, (__bridge void *)probe);
      probe.handler((id<MTLDrawable>)probe);
      probe.handler = nil;
      require(attachWithValidUpdate(leased), "recovered surface attaches before the display-loss test");
      ((CAMetalDisplayLink *)state.link).delegate = nil;
      const auto probeDrawable = (id<CAMetalDrawable>)probe;
      const auto started = CACurrentMediaTime();
      unsigned submitted = 0;
      void (^lateManagedHandler)(id<MTLDrawable>) = nil;
      while (CACurrentMediaTime() - started < 1.5 && attachWithValidUpdate(probeDrawable, 0.008)) {
        void *claimed = nullptr;
        require(video::acquireDrawable((__bridge void *)layer, &claimed) &&
                    claimed == (__bridge void *)probe &&
                    video::shouldPresent((__bridge void *)layer, claimed),
                "compatible managed drawables continue to reach command-buffer submission");
        ++submitted;
        // Metal can report a dropped drawable or never deliver its handler.
        if (submitted % 2 == 0 && probe.handler) {
          probe.presentedTime = 0;
          probe.handler(probeDrawable);
        } else if (probe.handler) {
          lateManagedHandler = probe.handler;
        }
        probe.handler = nil;
      }
      require(submitted > 1 && state.link == nil && state.retryAfter > CACurrentMediaTime(),
              "continued submissions without a displayed frame must detach to timer pacing");
      require(displayStalls == 1, "the owner learns of display loss once per stalled link");
      require(lateManagedHandler != nil, "a managed display observer was left outstanding");
      probe.presentedTime = CACurrentMediaTime();
      lateManagedHandler(probeDrawable);
      require(link.needsOrdinaryFrame(), "late managed feedback cannot authorize the recovery handoff");
      const auto beforeRecovery = layer.acquisitions;
      render();
      require(layer.acquisitions == beforeRecovery + 1,
              "the first recovery frame acquires an ordinary drawable");
      std::puts("deterministic native attachment/lease checks passed (callbacks were seeded)");
    } else {
      std::puts("native attachment checks unavailable before macOS 14/iOS 17; provider checks passed");
    }
    // Layout can publish a new layer extent before its resize event reaches
    // the renderer. Both a supplied new drawable and handled-nil must remain
    // safe with old depth/MSAA attachments. The next reconciled frame presents.
    asobmashowMetalSetDrawableProvider(&provider);
    allowPresentation = true;
    for (const auto options : {uint32_t(0), uint32_t(BGFX_RESET_MSAA_X2),
                              uint32_t(BGFX_RESET_MSAA_X2 | BGFX_RESET_SRGB_BACKBUFFER)}) {
      const auto flags = BGFX_RESET_FLIP_AFTER_RENDER | options;
      bgfx::reset(16, 16, flags);
      bgfx::frame();
      bgfx::setViewRect(0, 0, 0, 16, 16);
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x123456ff);
      layer.drawableSize = CGSizeMake(32, 8);
      id<CAMetalDrawable> resized = [layer nextDrawable];
      require(resized != nil, "resized layer supplies a drawable");
      supplied = (__bridge void *)resized;
      const auto beforePresent = presentationCalls;
      const auto beforeAcquire = layer.acquisitions;
      bgfx::touch(0);
      bgfx::frame();
      require(presentationCalls == beforePresent && layer.acquisitions == beforeAcquire,
              "new layer extent cannot present against stale renderer attachments");
      supplied = nullptr;
      bgfx::touch(0);
      bgfx::frame();
      require(presentationCalls == beforePresent && layer.acquisitions == beforeAcquire,
              "handled-nil uses compatible fallback attachments without reacquiring");

      asobmashowMetalSetDrawableProvider(nullptr);
      bgfx::touch(0);
      bgfx::frame();
      require(layer.acquisitions == beforeAcquire + 1,
              "ordinary acquisition also rejects resized drawables before attachment reconciliation");
      asobmashowMetalSetDrawableProvider(&provider);

      bgfx::reset(32, 8, flags);
      bgfx::setViewRect(0, 0, 0, 32, 8);
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x123456ff);
      supplied = (__bridge void *)resized;
      bgfx::touch(0);
      bgfx::frame();
      require(presentationCalls == beforePresent + 1 && layer.acquisitions == beforeAcquire + 1,
              "reconciling renderer attachments resumes the supplied drawable");
      supplied = nullptr;
      resized = nil;
    }
    // Secondary swap chains must use their own extent, not the main window's.
    auto *secondaryLayer = [AsoDrawableProbeLayer new];
    const auto secondary = bgfx::createFrameBuffer((__bridge void *)secondaryLayer, 12, 24);
    require(bgfx::isValid(secondary), "secondary Metal swap chain created");
    bgfx::frame();
    id<CAMetalDrawable> secondaryDrawable = [secondaryLayer nextDrawable];
    require(secondaryDrawable != nil, "secondary layer supplies a drawable");
    supplied = (__bridge void *)secondaryDrawable;
    const auto beforeSecondaryPresent = presentationCalls;
    bgfx::setViewFrameBuffer(1, secondary);
    bgfx::setViewRect(1, 0, 0, 12, 24);
    bgfx::setViewClear(1, BGFX_CLEAR_COLOR, 0x123456ff);
    bgfx::touch(1);
    bgfx::frame();
    require(presentationCalls == beforeSecondaryPresent + 1 && secondaryLayer.acquisitions == 1,
            "secondary drawable presents using its own attachments");
    supplied = nullptr;
    secondaryDrawable = nil;
    bgfx::destroy(secondary);
    bgfx::frame();
    asobmashowMetalSetDrawableProvider(nullptr);
    bgfx::shutdown();
    layer = nil;
  }
}
