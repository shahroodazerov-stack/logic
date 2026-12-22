/*
This file is part of Darling.

Copyright (C) 2020 Lubos Dolezel

Darling is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Darling is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "AUGraph.h"
#include "Show.h"
#include <AudioToolbox/AudioComponent.h>
#include <AudioToolbox/AudioOutputUnit.h>
#include <CarbonCore/Components.h>
#include <CoreAudio/HostTime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <atomic>
#include <list>
#include <map>
#include <mutex>
#include <pthread.h>
#include <set>
#include <unistd.h>
#include <vector>

// A graph has the nodes and interactions its client asked for, and what has been applied to the
// Audio Units. Until AUGraphInitialize() nothing is applied; from then on AUGraphUpdate()
// brings the units up to date. It prepares everything it can first and exchanges the inputs of
// units that are rendering between two render cycles; if a step fails, all are undone.

namespace {

struct Node
{
	AUNode id;
	AudioComponentDescription desc = {};
	AudioUnit unit = nullptr;		// for a subgraph, its output unit
	AUGraph subgraph = nullptr;
	std::vector<UInt8> classData;	// for kAudioUnitProperty_ClassInfo, once opened
	bool initialized = false;
	bool removed = false;			// no longer the client's, still in use by rendering

	bool isOutput() const { return !subgraph && desc.componentType == kAudioUnitType_Output; }
};

typedef std::pair<AUNode, UInt32> Input;

bool operator==(const AUNodeInteraction& a, const AUNodeInteraction& b)
{
	if (a.nodeInteractionType != b.nodeInteractionType)
		return false;
	if (a.nodeInteractionType == kAUNodeInteraction_Connection)
	{
		const AUNodeConnection &x = a.nodeInteraction.connection, &y = b.nodeInteraction.connection;
		return x.sourceNode == y.sourceNode && x.sourceOutputNumber == y.sourceOutputNumber && x.destNode == y.destNode && x.destInputNumber == y.destInputNumber;
	}
	const AUNodeRenderCallback &x = a.nodeInteraction.inputCallback, &y = b.nodeInteraction.inputCallback;
	return x.destNode == y.destNode && x.destInputNumber == y.destInputNumber && x.cback.inputProc == y.cback.inputProc && x.cback.inputProcRefCon == y.cback.inputProcRefCon;
}

bool isConnection(const AUNodeInteraction& i) { return i.nodeInteractionType == kAUNodeInteraction_Connection; }
Input inputOf(const AUNodeInteraction& i)
{
	if (isConnection(i))
		return { i.nodeInteraction.connection.destNode, i.nodeInteraction.connection.destInputNumber };
	return { i.nodeInteraction.inputCallback.destNode, i.nodeInteraction.inputCallback.destInputNumber };
}
bool involves(const AUNodeInteraction& i, AUNode node)
{
	return inputOf(i).first == node || (isConnection(i) && i.nodeInteraction.connection.sourceNode == node);
}

} // namespace

struct OpaqueAUGraph
{
	OpaqueAUGraph();
	~OpaqueAUGraph();

	OSStatus add(Node node, AUNode* out);
	OSStatus remove(AUNode id);
	OSStatus open();
	OSStatus close();
	OSStatus initialize();
	OSStatus uninitialize();
	OSStatus start();
	OSStatus stop();
	OSStatus update(Boolean* updated);
	OSStatus connect(const AUNodeInteraction& interaction);
	OSStatus addNotify(AURenderCallbackStruct notify);
	OSStatus removeNotify(AURenderCallbackStruct notify);

	// The client's node, not one that only waits to be let go
	Node* find(AUNode id)
	{
		Node* n = findAny(id);
		return n && !n->removed ? n : nullptr;
	}
	Node* output()
	{
		for (Node& n : nodes)
			if (n.isOutput() && !n.removed)
				return &n;
		return nullptr;
	}
	bool onRenderThread() const { return rendering && pthread_equal(renderThread, pthread_self()); }

	std::recursive_mutex mutex;
	std::list<Node> nodes;
	std::vector<AUNodeInteraction> interactions;
	bool opened = false, initialized = false, running = false;
	std::atomic<Float32> averageLoad { 0 }, maximumLoad { 0 };
private:
	Node* findAny(AUNode id)
	{
		for (Node& n : nodes)
			if (n.id == id)
				return &n;
		return nullptr;
	}
	OSStatus openNode(Node& node);
	void closeNode(Node& node);
	bool reaches(AUNode from, AUNode to);
	bool involved(const Node& node);
	std::vector<Node*> upstreamFirst();
	OSStatus applyInput(const Input& input, const AUNodeInteraction* interaction);
	OSStatus applyInputs(AUNode dest, std::vector<Input>& done);
	void revert(const Input& input);
	void dropConnectionsFrom(AUNode source);
	OSStatus commit();
	bool pauseRendering();
	void resumeRendering() { pthread_mutex_unlock(&renderMutex); }
	static OSStatus watch(void* self, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32 bus, UInt32 frames, AudioBufferList* data);

	std::map<Input, AUNodeInteraction> applied;
	std::vector<AURenderCallbackStruct> notifies;
	AUNode nextID = 1;

	// held by a render cycle, and while inputs are exchanged
	pthread_mutex_t renderMutex = PTHREAD_MUTEX_INITIALIZER;
	pthread_t renderThread = nullptr;
	std::atomic<bool> rendering { false };
	UInt64 cycleStart = 0;
	std::atomic<Float64> sampleRate { 0 };
};

static std::mutex g_graphsMutex;
static std::set<AUGraph> g_graphs;

OpaqueAUGraph::OpaqueAUGraph()
{
	std::lock_guard<std::mutex> l(g_graphsMutex);
	g_graphs.insert(this);
}

OpaqueAUGraph::~OpaqueAUGraph()
{
	close();
	for (Node& n : nodes)
		delete n.subgraph;
	std::lock_guard<std::mutex> l(g_graphsMutex);
	g_graphs.erase(this);
}

// MARK: Nodes

OSStatus OpaqueAUGraph::add(Node node, AUNode* out)
{
	if (node.isOutput() && output())
		return kAUGraphErr_OutputNodeErr;
	node.id = nextID;
	if (opened)
	{
		OSStatus status = openNode(node);
		if (status != noErr)
			return status;
	}
	nodes.push_back(std::move(node));
	*out = nextID++;
	return noErr;
}

OSStatus OpaqueAUGraph::openNode(Node& node)
{
	OSStatus status;
	if (node.subgraph)
	{
		status = node.subgraph->open();
		if (status != noErr)
			return status;
		if (Node* out = node.subgraph->output())
			node.unit = out->unit;
		return noErr;
	}
	AudioComponent component = AudioComponentFindNext(nullptr, &node.desc);
	if (!component)
		return invalidComponentID;
	status = AudioComponentInstanceNew(component, &node.unit);
	if (status == noErr && !node.classData.empty())
		status = AudioUnitSetProperty(node.unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, node.classData.data(), node.classData.size());
	if (status == noErr && node.isOutput())
	{
		status = AudioUnitAddRenderNotify(node.unit, watch, this);
		for (size_t i = 0; i < notifies.size() && status == noErr; i++)
			status = AudioUnitAddRenderNotify(node.unit, notifies[i].inputProc, notifies[i].inputProcRefCon);
	}
	if (status != noErr)
		closeNode(node);
	return status;
}

void OpaqueAUGraph::closeNode(Node& node)
{
	if (node.subgraph)
		node.subgraph->close();
	else if (node.unit)
	{
		if (node.initialized)
			AudioUnitUninitialize(node.unit);
		AudioComponentInstanceDispose(node.unit);
	}
	node.unit = nullptr;
	node.initialized = false;
}

OSStatus OpaqueAUGraph::remove(AUNode id)
{
	Node* node = find(id);
	if (!node)
		return kAUGraphErr_NodeNotFound;
	if (running && node->isOutput())
		return kAUGraphErr_CannotDoInCurrentContext;
	interactions.erase(std::remove_if(interactions.begin(), interactions.end(), [id](const AUNodeInteraction& i) { return involves(i, id); }), interactions.end());
	node->removed = true;
	if (!initialized)
		commit();
	return noErr;
}

// MARK: Interactions

// Whether audio of `from` gets to `to`. What an output unit delivers comes from outside of
// the graph.
bool OpaqueAUGraph::reaches(AUNode from, AUNode to)
{
	if (from == to)
		return true;
	for (const AUNodeInteraction& i : interactions)
		if (isConnection(i) && i.nodeInteraction.connection.sourceNode == from && !find(from)->isOutput() && reaches(i.nodeInteraction.connection.destNode, to))
			return true;
	return false;
}

OSStatus OpaqueAUGraph::connect(const AUNodeInteraction& interaction)
{
	const Input input = inputOf(interaction);
	const Node* dest = find(input.first);
	if (!dest)
		return kAUGraphErr_NodeNotFound;
	if (dest->subgraph)
		return kAUGraphErr_InvalidConnection;
	if (isConnection(interaction))
	{
		const Node* source = find(interaction.nodeInteraction.connection.sourceNode);
		if (!source)
			return kAUGraphErr_NodeNotFound;
		if (!source->isOutput() && reaches(dest->id, source->id))
			return kAUGraphErr_InvalidConnection;
	}
	for (AUNodeInteraction& i : interactions)
		if (inputOf(i) == input)
		{
			// only a callback may take the place of a callback
			if (isConnection(i) || isConnection(interaction))
				return kAUGraphErr_InvalidConnection;
			i = interaction;
			return noErr;
		}
	interactions.push_back(interaction);
	return noErr;
}

// Makes one input of a unit what `interaction` says, or nothing
OSStatus OpaqueAUGraph::applyInput(const Input& input, const AUNodeInteraction* interaction)
{
	Node* dest = findAny(input.first);
	if (!dest || !dest->unit)
		return kAUGraphErr_InvalidAudioUnit;
	const auto old = applied.find(input);
	if (interaction ? !isConnection(*interaction) : (old != applied.end() && !isConnection(old->second)))
	{
		const AURenderCallbackStruct callback = interaction ? interaction->nodeInteraction.inputCallback.cback : AURenderCallbackStruct {};
		return AudioUnitSetProperty(dest->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, input.second, &callback, sizeof(callback));
	}
	AudioUnitConnection connection = { nullptr, 0, input.second };
	if (interaction)
	{
		Node* source = findAny(interaction->nodeInteraction.connection.sourceNode);
		if (!source || !source->unit)
			return kAUGraphErr_InvalidAudioUnit;
		connection.sourceAudioUnit = source->unit;
		connection.sourceOutputNumber = interaction->nodeInteraction.connection.sourceOutputNumber;
	}
	return AudioUnitSetProperty(dest->unit, kAudioUnitProperty_MakeConnection, kAudioUnitScope_Input, input.second, &connection, sizeof(connection));
}

// Brings the inputs of a node up to date. `applied` is left to the caller; the inputs that were
// touched are added to `done`.
OSStatus OpaqueAUGraph::applyInputs(AUNode dest, std::vector<Input>& done)
{
	for (const auto& a : applied)
		if (a.first.first == dest && std::none_of(interactions.begin(), interactions.end(), [&](const AUNodeInteraction& i) { return inputOf(i) == a.first; }))
		{
			done.push_back(a.first);
			OSStatus status = applyInput(a.first, nullptr);
			if (status != noErr)
				return status;
		}
	for (const AUNodeInteraction& i : interactions)
	{
		const Input input = inputOf(i);
		const auto old = applied.find(input);
		if (input.first != dest || (old != applied.end() && old->second == i))
			continue;
		done.push_back(input);
		OSStatus status = applyInput(input, &i);
		if (status != noErr)
			return status;
	}
	return noErr;
}

// Undoes what applyInputs() did to one input
void OpaqueAUGraph::revert(const Input& input)
{
	const auto old = applied.find(input);
	if (old != applied.end())
	{
		applyInput(input, &old->second);
		return;
	}
	const AudioUnitConnection none = { nullptr, 0, input.second };
	AudioUnitSetProperty(findAny(input.first)->unit, kAudioUnitProperty_MakeConnection, kAudioUnitScope_Input, input.second, &none, sizeof(none));
}

// MARK: Committing

bool OpaqueAUGraph::involved(const Node& node)
{
	if (node.removed)
		return false;
	return node.isOutput() || std::any_of(interactions.begin(), interactions.end(), [&](const AUNodeInteraction& i) { return involves(i, node.id); });
}

std::vector<Node*> OpaqueAUGraph::upstreamFirst()
{
	std::vector<Node*> sorted, rest;
	for (Node& n : nodes)
		rest.push_back(&n);
	while (!rest.empty())
	{
		// there is one without sources among the rest, as there are no cycles
		auto next = std::find_if(rest.begin(), rest.end(), [&](Node* n) {
			return std::none_of(interactions.begin(), interactions.end(), [&](const AUNodeInteraction& i) {
				return isConnection(i) && inputOf(i).first == n->id
					&& std::any_of(rest.begin(), rest.end(), [&](Node* r) { return r->id == i.nodeInteraction.connection.sourceNode && !r->isOutput(); });
			});
		});
		if (next == rest.end())
			next = rest.begin();
		sorted.push_back(*next);
		rest.erase(next);
	}
	return sorted;
}

// Waits for the end of a render cycle and keeps the next one from starting
bool OpaqueAUGraph::pauseRendering()
{
	// a cycle that takes seconds is stuck
	for (int i = 0; i < 4000; i++)
	{
		if (pthread_mutex_trylock(&renderMutex) == 0)
			return true;
		usleep(500);
	}
	return false;
}

OSStatus OpaqueAUGraph::commit()
{
	OSStatus status = noErr;
	std::vector<Node*> fresh;
	std::vector<Input> done;
	size_t prepared = 0;

	if (initialized)
	{
		const std::vector<Node*> order = upstreamFirst();
		// units that do not render yet
		for (Node* n : order)
		{
			if (n->initialized || !involved(*n))
				continue;
			fresh.push_back(n);
			status = n->subgraph ? n->subgraph->initialize() : applyInputs(n->id, done);
			if (status == noErr && !n->subgraph)
				status = AudioUnitInitialize(n->unit);
			if (status != noErr)
				break;
			n->initialized = true;
		}
		prepared = done.size();
		if (status == noErr)
		{
			if (!pauseRendering())
				status = kAUGraphErr_CannotDoInCurrentContext;
			else
			{
				for (Node* n : order)
					if (status == noErr && n->initialized && !n->subgraph && std::find(fresh.begin(), fresh.end(), n) == fresh.end())
						status = applyInputs(n->id, done);
				if (status != noErr)
					// back to what was there, as long as nothing renders
					for (size_t i = done.size(); i-- > prepared;)
						revert(done[i]);
				resumeRendering();
			}
		}
		if (status != noErr)
		{
			for (Node* n : fresh)
			{
				if (n->initialized)
					n->subgraph ? n->subgraph->uninitialize() : AudioUnitUninitialize(n->unit);
				n->initialized = false;
			}
			for (size_t i = 0; i < prepared; i++)
				revert(done[i]);
			return status;
		}
		for (const Input& input : done)
			applied.erase(input);
		for (const AUNodeInteraction& i : interactions)
			applied[inputOf(i)] = i;
	}

	// Nothing renders what is not involved any more
	for (auto it = nodes.begin(); it != nodes.end();)
	{
		if (it->initialized && !involved(*it))
		{
			it->subgraph ? it->subgraph->uninitialize() : AudioUnitUninitialize(it->unit);
			it->initialized = false;
		}
		if (!it->removed)
		{
			++it;
			continue;
		}
		dropConnectionsFrom(it->id);
		closeNode(*it);
		delete it->subgraph;
		it = nodes.erase(it);
	}
	return noErr;
}

// Forgets the inputs of a node that is about to go, and disconnects it from the others
void OpaqueAUGraph::dropConnectionsFrom(AUNode source)
{
	for (auto it = applied.begin(); it != applied.end();)
	{
		if (!involves(it->second, source))
		{
			++it;
			continue;
		}
		applyInput(it->first, nullptr);
		it = applied.erase(it);
	}
}

// MARK: State

OSStatus OpaqueAUGraph::open()
{
	if (opened)
		return noErr;
	for (Node& n : nodes)
	{
		OSStatus status = openNode(n);
		if (status != noErr)
		{
			for (Node& other : nodes)
				closeNode(other);
			return status;
		}
	}
	opened = true;
	return noErr;
}

OSStatus OpaqueAUGraph::close()
{
	uninitialize();
	for (const auto& a : applied)
		applyInput(a.first, nullptr);
	applied.clear();
	for (Node& n : nodes)
		closeNode(n);
	opened = false;
	return noErr;
}

OSStatus OpaqueAUGraph::initialize()
{
	if (initialized)
		return noErr;
	if (!opened)
		return kAudioUnitErr_Uninitialized;
	initialized = true;
	OSStatus status = commit();
	if (status != noErr)
	{
		initialized = false;
		return status;
	}
	sampleRate = graphRenderRate(this);
	averageLoad = maximumLoad = 0;
	return noErr;
}

OSStatus OpaqueAUGraph::uninitialize()
{
	if (!initialized)
		return noErr;
	stop();
	for (Node& n : nodes)
	{
		if (n.initialized)
			n.subgraph ? n.subgraph->uninitialize() : AudioUnitUninitialize(n.unit);
		n.initialized = false;
	}
	initialized = false;
	// edits that were never committed
	commit();
	return noErr;
}

OSStatus OpaqueAUGraph::start()
{
	if (!initialized)
		return kAudioUnitErr_Uninitialized;
	Node* out = output();
	if (!out)
		return kAUGraphErr_OutputNodeErr;
	if (running)
		return noErr;
	OSStatus status = AudioOutputUnitStart(out->unit);
	running = status == noErr;
	return status;
}

OSStatus OpaqueAUGraph::stop()
{
	if (!running)
		return noErr;
	OSStatus status = AudioOutputUnitStop(output()->unit);
	running = status != noErr;
	return status;
}

OSStatus OpaqueAUGraph::update(Boolean* updated)
{
	if (updated)
		*updated = false;
	if (onRenderThread())
		// the change has to wait for the end of this very cycle
		return updated ? OSStatus(noErr) : OSStatus(kAUGraphErr_CannotDoInCurrentContext);
	OSStatus status = initialized ? commit() : OSStatus(noErr);
	if (updated)
		*updated = status == noErr;
	return status;
}

// MARK: Rendering

OSStatus OpaqueAUGraph::addNotify(AURenderCallbackStruct notify)
{
	Node* out = output();
	if (out && out->unit)
	{
		OSStatus status = AudioUnitAddRenderNotify(out->unit, notify.inputProc, notify.inputProcRefCon);
		if (status != noErr)
			return status;
	}
	notifies.push_back(notify);
	return noErr;
}

OSStatus OpaqueAUGraph::removeNotify(AURenderCallbackStruct notify)
{
	auto it = std::find_if(notifies.begin(), notifies.end(), [&](const AURenderCallbackStruct& n) { return n.inputProc == notify.inputProc && n.inputProcRefCon == notify.inputProcRefCon; });
	if (it == notifies.end())
		return kAudio_ParamError;
	notifies.erase(it);
	Node* out = output();
	return out && out->unit ? AudioUnitRemoveRenderNotify(out->unit, notify.inputProc, notify.inputProcRefCon) : OSStatus(noErr);
}

OSStatus OpaqueAUGraph::watch(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList*)
{
	OpaqueAUGraph* self = static_cast<OpaqueAUGraph*>(user);
	if (*flags & kAudioUnitRenderAction_PreRender)
	{
		// a cycle that was cut short did not say so
		if (!self->onRenderThread())
			pthread_mutex_lock(&self->renderMutex);
		self->renderThread = pthread_self();
		self->rendering = true;
		self->cycleStart = AudioGetCurrentHostTime();
	}
	else if ((*flags & kAudioUnitRenderAction_PostRender) && self->onRenderThread())
	{
		if (self->sampleRate > 0 && frames)
		{
			const Float32 load = AudioConvertHostTimeToNanos(AudioGetCurrentHostTime() - self->cycleStart) * 1e-9 * self->sampleRate / frames;
			self->averageLoad = self->averageLoad + (load - self->averageLoad) * 0.1f;
			if (load > self->maximumLoad)
				self->maximumLoad = load;
		}
		self->rendering = false;
		pthread_mutex_unlock(&self->renderMutex);
	}
	return noErr;
}

// MARK: The API

namespace {
// The render thread must not wait for a thread that waits for it
struct Lock
{
	explicit Lock(AUGraph graph) : m_graph(graph)
	{
		if (!graph->onRenderThread())
			graph->mutex.lock();
		else if (!graph->mutex.try_lock())
			m_graph = nullptr;
	}
	~Lock()
	{
		if (m_graph)
			m_graph->mutex.unlock();
	}
	explicit operator bool() const { return m_graph; }
	AUGraph m_graph;
};
} // namespace

#define ENTER(graph, valid) \
	if (!(graph) || !(valid)) \
		return kAudio_ParamError; \
	Lock lock(graph); \
	if (!lock) \
		return kAUGraphErr_CannotDoInCurrentContext

OSStatus NewAUGraph(AUGraph* outGraph)
{
	if (!outGraph)
		return kAudio_ParamError;
	*outGraph = new OpaqueAUGraph;
	return noErr;
}

OSStatus DisposeAUGraph(AUGraph graph)
{
	if (!graph)
		return kAudio_ParamError;
	if (graph->onRenderThread())
		return kAUGraphErr_CannotDoInCurrentContext;
	delete graph;
	return noErr;
}

OSStatus AUGraphAddNode(AUGraph graph, const AudioComponentDescription* desc, AUNode* outNode)
{
	ENTER(graph, desc && outNode);
	Node node;
	node.desc = *desc;
	return graph->add(std::move(node), outNode);
}

OSStatus AUGraphNewNode(AUGraph graph, const ComponentDescription* desc, UInt32 size, const void* data, AUNode* outNode)
{
	ENTER(graph, desc && outNode && (data || !size));
	Node node;
	node.desc = { desc->componentType, desc->componentSubType, desc->componentManufacturer, UInt32(desc->componentFlags), UInt32(desc->componentFlagsMask) };
	if (size)
		node.classData.assign(static_cast<const UInt8*>(data), static_cast<const UInt8*>(data) + size);
	return graph->add(std::move(node), outNode);
}

OSStatus AUGraphNewNodeSubGraph(AUGraph graph, AUNode* outNode)
{
	ENTER(graph, outNode);
	Node node;
	node.subgraph = new OpaqueAUGraph;
	AUGraph subgraph = node.subgraph;
	OSStatus status = graph->add(std::move(node), outNode);
	if (status != noErr)
		delete subgraph;
	return status;
}

OSStatus AUGraphRemoveNode(AUGraph graph, AUNode node)
{
	ENTER(graph, true);
	return graph->remove(node);
}

OSStatus AUGraphGetNodeCount(AUGraph graph, UInt32* outCount)
{
	ENTER(graph, outCount);
	*outCount = std::count_if(graph->nodes.begin(), graph->nodes.end(), [](const Node& n) { return !n.removed; });
	return noErr;
}

OSStatus AUGraphGetIndNode(AUGraph graph, UInt32 index, AUNode* outNode)
{
	ENTER(graph, outNode);
	for (const Node& n : graph->nodes)
		if (!n.removed && index-- == 0)
		{
			*outNode = n.id;
			return noErr;
		}
	return kAUGraphErr_NodeNotFound;
}

OSStatus AUGraphNodeInfo(AUGraph graph, AUNode id, AudioComponentDescription* outDesc, AudioUnit* outUnit)
{
	ENTER(graph, true);
	const Node* node = graph->find(id);
	if (!node)
		return kAUGraphErr_NodeNotFound;
	if (outDesc)
		*outDesc = node->desc;
	if (outUnit)
		*outUnit = node->subgraph && node->subgraph->output() ? node->subgraph->output()->unit : node->unit;
	return noErr;
}

OSStatus AUGraphGetNodeInfo(AUGraph graph, AUNode id, ComponentDescription* outDesc, UInt32* outSize, void** outData, AudioUnit* outUnit)
{
	ENTER(graph, true);
	Node* node = graph->find(id);
	if (!node)
		return kAUGraphErr_NodeNotFound;
	if (outDesc)
		*outDesc = { node->desc.componentType, node->desc.componentSubType, node->desc.componentManufacturer, node->desc.componentFlags, node->desc.componentFlagsMask };
	if (outSize)
		*outSize = node->classData.size();
	if (outData)
		*outData = node->classData.empty() ? nullptr : node->classData.data();
	if (outUnit)
		*outUnit = node->unit;
	return noErr;
}

OSStatus AUGraphGetNodeInfoSubGraph(AUGraph graph, AUNode id, AUGraph* outSubGraph)
{
	ENTER(graph, outSubGraph);
	const Node* node = graph->find(id);
	if (!node || !node->subgraph)
		return kAUGraphErr_NodeNotFound;
	*outSubGraph = node->subgraph;
	return noErr;
}

OSStatus AUGraphIsNodeSubGraph(AUGraph graph, AUNode id, Boolean* outFlag)
{
	ENTER(graph, outFlag);
	const Node* node = graph->find(id);
	if (!node)
		return kAUGraphErr_NodeNotFound;
	*outFlag = node->subgraph != nullptr;
	return noErr;
}

OSStatus AUGraphConnectNodeInput(AUGraph graph, AUNode source, UInt32 output, AUNode dest, UInt32 input)
{
	ENTER(graph, true);
	AUNodeInteraction i = {};
	i.nodeInteractionType = kAUNodeInteraction_Connection;
	i.nodeInteraction.connection = { source, output, dest, input };
	return graph->connect(i);
}

OSStatus AUGraphSetNodeInputCallback(AUGraph graph, AUNode dest, UInt32 input, const AURenderCallbackStruct* callback)
{
	ENTER(graph, callback);
	AUNodeInteraction i = {};
	i.nodeInteractionType = kAUNodeInteraction_InputCallback;
	i.nodeInteraction.inputCallback = { dest, input, *callback };
	return graph->connect(i);
}

OSStatus AUGraphDisconnectNodeInput(AUGraph graph, AUNode dest, UInt32 input)
{
	ENTER(graph, true);
	if (!graph->find(dest))
		return kAUGraphErr_NodeNotFound;
	auto it = std::find_if(graph->interactions.begin(), graph->interactions.end(), [&](const AUNodeInteraction& i) { return inputOf(i) == Input(dest, input); });
	if (it == graph->interactions.end())
		return kAUGraphErr_InvalidConnection;
	graph->interactions.erase(it);
	return noErr;
}

OSStatus AUGraphClearConnections(AUGraph graph)
{
	ENTER(graph, true);
	graph->interactions.clear();
	return noErr;
}

OSStatus AUGraphGetNumberOfInteractions(AUGraph graph, UInt32* outCount)
{
	ENTER(graph, outCount);
	*outCount = graph->interactions.size();
	return noErr;
}

OSStatus AUGraphGetInteractionInfo(AUGraph graph, UInt32 index, AUNodeInteraction* out)
{
	ENTER(graph, out);
	if (index >= graph->interactions.size())
		return kAudio_ParamError;
	*out = graph->interactions[index];
	return noErr;
}

OSStatus AUGraphCountNodeInteractions(AUGraph graph, AUNode node, UInt32* outCount)
{
	ENTER(graph, outCount);
	if (!graph->find(node))
		return kAUGraphErr_NodeNotFound;
	*outCount = std::count_if(graph->interactions.begin(), graph->interactions.end(), [node](const AUNodeInteraction& i) { return involves(i, node); });
	return noErr;
}

OSStatus AUGraphGetNodeInteractions(AUGraph graph, AUNode node, UInt32* ioCount, AUNodeInteraction* out)
{
	ENTER(graph, ioCount && (out || !*ioCount));
	if (!graph->find(node))
		return kAUGraphErr_NodeNotFound;
	UInt32 count = 0;
	for (const AUNodeInteraction& i : graph->interactions)
		if (involves(i, node) && count < *ioCount)
			out[count++] = i;
	*ioCount = count;
	return noErr;
}

OSStatus AUGraphUpdate(AUGraph graph, Boolean* outIsUpdated)
{
	ENTER(graph, true);
	return graph->update(outIsUpdated);
}

OSStatus AUGraphOpen(AUGraph graph)
{
	ENTER(graph, true);
	return graph->open();
}

OSStatus AUGraphClose(AUGraph graph)
{
	ENTER(graph, true);
	if (graph->onRenderThread())
		return kAUGraphErr_CannotDoInCurrentContext;
	return graph->close();
}

OSStatus AUGraphInitialize(AUGraph graph)
{
	ENTER(graph, true);
	return graph->initialize();
}

OSStatus AUGraphUninitialize(AUGraph graph)
{
	ENTER(graph, true);
	if (graph->onRenderThread())
		return kAUGraphErr_CannotDoInCurrentContext;
	return graph->uninitialize();
}

OSStatus AUGraphStart(AUGraph graph)
{
	ENTER(graph, true);
	return graph->start();
}

OSStatus AUGraphStop(AUGraph graph)
{
	ENTER(graph, true);
	return graph->stop();
}

OSStatus AUGraphIsOpen(AUGraph graph, Boolean* out)
{
	ENTER(graph, out);
	*out = graph->opened;
	return noErr;
}

OSStatus AUGraphIsInitialized(AUGraph graph, Boolean* out)
{
	ENTER(graph, out);
	*out = graph->initialized;
	return noErr;
}

OSStatus AUGraphIsRunning(AUGraph graph, Boolean* out)
{
	ENTER(graph, out);
	*out = graph->running;
	return noErr;
}

OSStatus AUGraphGetCPULoad(AUGraph graph, Float32* out)
{
	if (!graph || !out)
		return kAudio_ParamError;
	*out = graph->averageLoad;
	return noErr;
}

// The largest since the last call
OSStatus AUGraphGetMaxCPULoad(AUGraph graph, Float32* out)
{
	if (!graph || !out)
		return kAudio_ParamError;
	*out = graph->maximumLoad.exchange(0);
	return noErr;
}

OSStatus AUGraphAddRenderNotify(AUGraph graph, AURenderCallback callback, void* user)
{
	ENTER(graph, callback);
	return graph->addNotify({ callback, user });
}

OSStatus AUGraphRemoveRenderNotify(AUGraph graph, AURenderCallback callback, void* user)
{
	ENTER(graph, callback);
	return graph->removeNotify({ callback, user });
}

double graphRenderRate(AUGraph graph)
{
	std::lock_guard<std::recursive_mutex> l(graph->mutex);
	const Node* out = graph->output();
	if (!out || !out->unit)
		return 0;
	// a device's rate is not the client's, who is asked in the format of the input
	AudioStreamBasicDescription format;
	UInt32 size = sizeof(format);
	const AudioUnitScope scope = out->desc.componentSubType == kAudioUnitSubType_GenericOutput ? kAudioUnitScope_Output : kAudioUnitScope_Input;
	return AudioUnitGetProperty(out->unit, kAudioUnitProperty_StreamFormat, scope, 0, &format, &size) == noErr ? format.mSampleRate : 0;
}

bool showGraph(void* object, FILE* out)
{
	AUGraph graph = static_cast<AUGraph>(object);
	std::lock_guard<std::mutex> l(g_graphsMutex);
	if (!g_graphs.count(graph))
		return false;
	std::lock_guard<std::recursive_mutex> l2(graph->mutex);
	fprintf(out, "AudioUnitGraph %p: %s%s%s\n", object, graph->opened ? "open" : "closed", graph->initialized ? ", initialized" : "", graph->running ? ", running" : "");
	for (const Node& n : graph->nodes)
	{
		if (n.removed)
			continue;
		if (n.subgraph)
			fprintf(out, "  node %d: subgraph %p\n", int(n.id), n.subgraph);
		else
		{
			const UInt32 codes[3] = { CFSwapInt32HostToBig(n.desc.componentType), CFSwapInt32HostToBig(n.desc.componentSubType), CFSwapInt32HostToBig(n.desc.componentManufacturer) };
			fprintf(out, "  node %d: '%.4s' '%.4s' '%.4s', instance %p%s\n", int(n.id), (const char*) &codes[0], (const char*) &codes[1], (const char*) &codes[2], n.unit, n.initialized ? ", initialized" : "");
		}
	}
	for (const AUNodeInteraction& i : graph->interactions)
	{
		if (isConnection(i))
			fprintf(out, "  node %d bus %u => node %d bus %u\n", int(i.nodeInteraction.connection.sourceNode), unsigned(i.nodeInteraction.connection.sourceOutputNumber),
				int(i.nodeInteraction.connection.destNode), unsigned(i.nodeInteraction.connection.destInputNumber));
		else
			fprintf(out, "  callback %p, %p => node %d bus %u\n", (void*) i.nodeInteraction.inputCallback.cback.inputProc, i.nodeInteraction.inputCallback.cback.inputProcRefCon,
				int(i.nodeInteraction.inputCallback.destNode), unsigned(i.nodeInteraction.inputCallback.destInputNumber));
	}
	return true;
}
