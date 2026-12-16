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
