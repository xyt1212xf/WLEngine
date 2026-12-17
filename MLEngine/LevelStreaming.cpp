#include "LevelStreaming.h"
namespace ML
{

	CLevelStreaming::CLevelStreaming()
	{

	}

	CLevelStreaming::~CLevelStreaming()
	{

	}

	void CLevelStreaming::Update(float DeltaTime)
	{

	}

	void CLevelStreaming::RequestLoad()
	{
		SetShouldBeLoaded(true);
		if (EStreamingState::Unloaded == State)
		{
			SetState(EStreamingState::Loading);
		}
	}

	void CLevelStreaming::RequestUnload()
	{
		SetShouldBeLoaded(false);
		if (State == EStreamingState::Loaded || State == EStreamingState::Loading)
		{
			SetState(EStreamingState::Unloading);
		}
	}

}
