#pragma once

#include <atomic>
#include <chrono>

#include <mln/gfx/renderer_backend.hpp>
#include <mln/mtl/mtl_fwd.hpp>
#include <mln/util/image.hpp>
#include <mln/util/size.hpp>
#include <mln/util/util.hpp>

#include <Foundation/NSSharedPtr.hpp>
#include <Metal/MTLDevice.hpp>
#include <Metal/MTLCommandQueue.hpp>

namespace mln {

class ProgramParameters;

namespace mtl {

using ProcAddress = void (*)();

class RendererBackend : public gfx::RendererBackend {
public:
    RendererBackend(gfx::ContextMode);
    ~RendererBackend() override;

    /// One-time shader initialization
    void initShaders(gfx::ShaderRegistry&, const ProgramParameters& programParameters) override;

    const MTLDevicePtr& getDevice() const { return device; }
    const MTLCommandQueuePtr& getCommandQueue() const { return commandQueue; }
    bool isBaseVertexInstanceDrawingSupported() const { return baseVertexInstanceDrawingSupported; }

    /// Off, a draw waits for its shaders, as a snapshot must have every layer.
    void setCompilesShadersAsynchronously(bool on) { asyncCompiles = on; }
    bool compilesShadersAsynchronously() const { return asyncCompiles; }

    /// How long a frame waits for a shader before the draw is left to a later one; a test takes none.
    void setCompileWait(std::chrono::microseconds wait) { compileWait = wait; }
    std::chrono::microseconds getCompileWait() const { return compileWait; }

protected:
    std::unique_ptr<gfx::Context> createContext() override;

    /// Reads the color pixel data from the currently bound framebuffer.
    PremultipliedImage readFramebuffer(const Size&);

    MTLDevicePtr device;
    MTLCommandQueuePtr commandQueue;
    bool baseVertexInstanceDrawingSupported = false;
    std::atomic<bool> asyncCompiles{false};
    // Long enough for a cache hit to draw in the same frame, short enough not to hold it.
    std::chrono::microseconds compileWait{4000};
};

} // namespace mtl
} // namespace mln
