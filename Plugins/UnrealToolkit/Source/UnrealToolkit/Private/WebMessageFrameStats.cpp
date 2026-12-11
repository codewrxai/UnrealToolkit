#include "WebMessageFrameStats.h"

#if !UE_BUILD_SHIPPING

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "UObject/UObjectIterator.h"
#include <atomic>

namespace UnrealToolkit::FrameStats
{
	/** The tag that starts the WebGPU RHI's per-frame counter line. */
	static const TCHAR* const WebGpuFrameTag = TEXT("WEBGPU_FRAME ");

	/** The field of that line holding the mean draws per frame (the leading space keeps "draws_indirect=" out). */
	static const TCHAR* const DrawsField = TEXT(" draws=");

	/** A WEBGPU_FRAME value older than this many seconds is stale (the line stopped, or another level is loading). */
	static constexpr double StaleAfterSeconds = 5.0;

	/** Keeps the latest WEBGPU_FRAME draws value; written from any thread the log is serialized on. */
	class FWebGpuFrameLineListener final : public FOutputDevice
	{
	public:
		/** Draws per frame of the latest line. */
		std::atomic<float> LatestDraws{ 0.0f };

		/** FPlatformTime::Seconds() of the latest line; 0 before the first. */
		std::atomic<double> LatestSeconds{ 0.0 };

		/** True while registered with GLog. */
		bool bListening = false;

		virtual void Serialize(const TCHAR* Message, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			const TOptional<float> Draws = ParseWebGpuFrameLine(Message);
			if (Draws.IsSet())
			{
				LatestDraws.store(Draws.GetValue(), std::memory_order_relaxed);
				LatestSeconds.store(FPlatformTime::Seconds(), std::memory_order_relaxed);
			}
		}

		virtual bool CanBeUsedOnAnyThread() const override { return true; }

		virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
	};

	/** The one listener of the process (the log is process-wide too). */
	static FWebGpuFrameLineListener& GetListener()
	{
		static FWebGpuFrameLineListener Listener;
		return Listener;
	}

	void StartListening()
	{
		FWebGpuFrameLineListener& Listener = GetListener();
		if (!Listener.bListening && GLog != nullptr)
		{
			GLog->AddOutputDevice(&Listener);
			Listener.bListening = true;
		}
	}

	void StopListening()
	{
		FWebGpuFrameLineListener& Listener = GetListener();
		if (Listener.bListening && GLog != nullptr)
		{
			GLog->RemoveOutputDevice(&Listener);
			Listener.bListening = false;
		}
	}

	TOptional<float> LatestWebGpuDrawsPerFrame()
	{
		const FWebGpuFrameLineListener& Listener = GetListener();
		const double LineSeconds = Listener.LatestSeconds.load(std::memory_order_relaxed);
		if (LineSeconds <= 0.0 || FPlatformTime::Seconds() - LineSeconds > StaleAfterSeconds)
		{
			return {};
		}
		return Listener.LatestDraws.load(std::memory_order_relaxed);
	}

	TOptional<float> ParseWebGpuFrameLine(const TCHAR* Line)
	{
		if (Line == nullptr || FCString::Strstr(Line, WebGpuFrameTag) == nullptr)
		{
			return {};
		}
		const TCHAR* Field = FCString::Strstr(Line, DrawsField);
		if (Field == nullptr)
		{
			return {};
		}
		return FCString::Atof(Field + FCString::Strlen(DrawsField));
	}

	FSceneMeshCount CountRecentlyRenderedMeshes(const UWorld* World, float RecentSeconds)
	{
		FSceneMeshCount Count;
		if (World == nullptr)
		{
			return Count;
		}
		for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		{
			const UStaticMeshComponent* Component = *It;
			if (Component->GetWorld() != World || !Component->IsRegistered() || !Component->IsVisible() || !Component->WasRecentlyRendered(RecentSeconds))
			{
				continue;
			}
			const UStaticMesh* Mesh = Component->GetStaticMesh();
			if (Mesh == nullptr)
			{
				continue;
			}
			const UInstancedStaticMeshComponent* Instanced = Cast<UInstancedStaticMeshComponent>(Component);
			const int32 Instances = Instanced != nullptr ? Instanced->GetInstanceCount() : 1;
			if (Instances == 0)
			{
				continue;
			}
			Count.Draws += Mesh->GetNumSections(0);
			Count.Triangles += int64(Mesh->GetNumTriangles(0)) * Instances;
		}
		return Count;
	}
}

#endif // !UE_BUILD_SHIPPING
