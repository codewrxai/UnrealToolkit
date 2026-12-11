// Frame statistics for the development-only debug:stats request, where the RHI's own counters are not filled.
//
// GNumDrawCallsRHI / GNumPrimitivesDrawnRHI come from the GPU profiler's event stream, and the WebGPU RHI of the Wasm
// platform emits only frame-time and frame-boundary events into it, so both read 0 on the web. Two sources replace them:
//   - the WebGPU RHI's own draw counter, which it logs as a WEBGPU_FRAME line (draws per frame, averaged over N frames)
//     when the game runs with -WebGPUStats=N; a log listener keeps the latest value;
//   - a game-thread count of the static meshes rendered in the last frames: one draw per mesh section (an instanced
//     component's section counts once for all its instances) and their triangles times their instances.
// Everything here is compiled out of Shipping builds.

#pragma once

#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

class UWorld;

namespace UnrealToolkit::FrameStats
{
	/** Static mesh draws and triangles of what was rendered recently, counted on the game thread. */
	struct FSceneMeshCount
	{
		/** Mesh sections of the rendered components: main-pass draws (shadow and post passes not included). */
		int32 Draws = 0;

		/** Triangles of the rendered components' first LOD, times their instance counts. */
		int64 Triangles = 0;
	};

	/** Starts listening to the log for WEBGPU_FRAME lines (safe to call more than once). */
	void StartListening();

	/** Stops listening to the log. */
	void StopListening();

	/**
	 * The WebGPU RHI's draws per frame from its latest WEBGPU_FRAME line.
	 * @return The mean draws per frame, or unset when no line arrived in the last few seconds (no -WebGPUStats=N, or not
	 *   on the WebGPU RHI).
	 */
	TOptional<float> LatestWebGpuDrawsPerFrame();

	/**
	 * Reads the draws-per-frame value of one WEBGPU_FRAME log line.
	 * @param Line - A log line.
	 * @return The value after " draws=", or unset when the line is not a WEBGPU_FRAME line.
	 */
	TOptional<float> ParseWebGpuFrameLine(const TCHAR* Line);

	/**
	 * Counts the static mesh components of a world rendered within the last RecentSeconds.
	 * @param World - The game world.
	 * @param RecentSeconds - How recently a component must have been rendered, in seconds.
	 * @return The draws and triangles.
	 */
	FSceneMeshCount CountRecentlyRenderedMeshes(const UWorld* World, float RecentSeconds);
}

#endif // !UE_BUILD_SHIPPING
