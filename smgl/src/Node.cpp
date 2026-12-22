#include "smgl/Node.hpp"

#include "smgl/LoggingPrivate.hpp"
#include "smgl/Utilities.hpp"

using namespace smgl;

Node::Node() : usesCacheDir{[]() { return false; }} {}

Node::Node(bool usesCacheDir)
    : usesCacheDir{[usesCacheDir]() { return usesCacheDir; }}
{
}

void Node::update()
{
    // Ignore nested calls, e.g. from compute
    if (state_ == State::Updating) {
        LogDebug("[Node::update]", "Node already updating");
        return;
    }

    // Load before inputs are applied, but only if there's something to do
    if (not isLoaded() and (is_stale_() or has_queued_input_())) {
        load();
    }

    // Restore the state on exit, even if the update throws
    struct StateGuard {
        State& state;
        State previous;
        ~StateGuard() { state = previous; }
    };
    StateGuard guard{state_, state_};
    state_ = State::Updating;

    // Check if inputs have updated
    LogDebug("[Node::update]", "Updating input ports");
    update_input_ports_();
    if (not stale_) {
        LogDebug("[Node::update]", "Ports have no updates");
        return;
    }

    // Compute
    LogDebug("[Node::update]", "Notifying output ports");
    notify_output_ports_(Port::State::Waiting);
    if (compute) {
        LogDebug("[Node::update]", "Calling compute");
        compute();
    }

    // Update outputs
    LogDebug("[Node::update]", "Updating output ports");
    update_output_ports_();

    // Output sources can also throw, so only clear once they've been posted
    stale_ = false;
}

auto Node::serialize(bool useCache, const filesystem::path& cacheRoot)
    -> Metadata
{
    // Unchanged data doesn't need to be loaded just to save it again.
    // Otherwise, load first since usesCacheDir() can depend on the state.
    auto nodeCache = cacheRoot / uuid_.string();
    const auto reuse = can_reuse_deferred_(useCache, nodeCache);
    if (not reuse) {
        load();
    }

    LogDebug("[Node::serialize]", "Building metadata");
    Metadata meta;
    meta["type"] = NodeName(this);
    meta["uuid"] = uuid_.string();
    meta["stale"] = is_stale_();

    // Make sure that the Node specifies that it uses the cacheDir
    // This stops the node from reading from a non-existent directory if
    // usesCacheDir() == false and useCache == true
    useCache &= usesCacheDir();

    // Construct the cache dir if needed
    if (useCache and not reuse and not filesystem::exists(nodeCache)) {
        LogDebug(
            "[Node::serialize]",
            "Creating cache directory:", nodeCache.string());
        filesystem::create_directories(nodeCache);
    }

    // Serialize port info
    LogDebug("[Node::serialize]", "Serializing input ports");
    meta["inputPorts"] = Metadata::object();
    for (const auto& ip : inputs_by_name_) {
        meta["inputPorts"][ip.first] = ip.second->serialize();
    }
    LogDebug("[Node::serialize]", "Serializing output ports");
    meta["outputPorts"] = Metadata::object();
    for (const auto& op : outputs_by_name_) {
        meta["outputPorts"][op.first] = op.second->serialize();
    }

    if (reuse) {
        LogDebug("[Node::serialize]", "Reusing unloaded data");
        meta["data"] = deferred_->data;
        return meta;
    }

    // Serialize the node
    LogDebug("[Node::serialize]", "Serializing child class");
    meta["data"] = serialize_(useCache, nodeCache);

    return meta;
}

void Node::deserialize(const Metadata& meta, const filesystem::path& cacheRoot)
{
    deserialize_info_(meta);
    deferred_.reset();

    // Load custom node state
    auto nodeCache = cacheRoot / uuid_.string();
    LogDebug("[Node::deserialize]", "Cache directory:", nodeCache.string());
    LogDebug("[Node::deserialize]", "Deserializing child class");
    deserialize_(meta["data"], nodeCache);
}

void Node::deserialize_lazy_(
    const Metadata& meta, const filesystem::path& cacheRoot, bool useCache)
{
    deserialize_info_(meta);

    // The working directory could change before the data is loaded
    auto nodeCache = filesystem::absolute(cacheRoot / uuid_.string());
    LogDebug("[Node::deserialize]", "Deferring load:", nodeCache.string());
    deferred_ = std::make_shared<const Deferred>(
        Deferred{meta["data"], nodeCache, useCache});
}

void Node::load()
{
    // Ignore nested calls, e.g. from member functions used in deserialize_
    if (isLoaded() or loading_) {
        return;
    }

    struct LoadingGuard {
        bool& loading;
        ~LoadingGuard() { loading = false; }
    };
    LoadingGuard guard{loading_};
    loading_ = true;

    LogDebug("[Node::load]", "Loading node:", uuid_.string());
    deserialize_(deferred_->data, deferred_->cacheDir);

    // Only clear on success so that a failed load can be retried
    deferred_.reset();
}

auto Node::isLoaded() const -> bool { return deferred_ == nullptr; }

auto Node::display_data_() -> Metadata
{
    if (not isLoaded()) {
        return deferred_->data;
    }
    return serialize(false, "")["data"];
}

auto Node::can_reuse_deferred_(
    bool useCache, const filesystem::path& nodeCache) const -> bool
{
    // Data can refer to files in the cache, so the cache has to match
    return not isLoaded() and useCache == deferred_->useCache and
           filesystem::weakly_canonical(filesystem::absolute(nodeCache)) ==
               filesystem::weakly_canonical(deferred_->cacheDir);
}

void Node::deserialize_info_(const Metadata& meta)
{
    uuid_ = Uuid::FromString(meta["uuid"].get<std::string>());
    LogDebug("[Node::deserialize]", "Node:", uuid_.string());

    // Not present in files written by older versions
    stale_ = meta.value("stale", false);

    // Deserialize port info
    LogDebug("[Node::deserialize]", "Loading input ports");
    for (const auto& n : meta["inputPorts"].items()) {
        LoadAndRegisterPort(
            n.key(), n.value(), inputs_by_uuid_, inputs_by_name_);
    }
    LogDebug("[Node::deserialize]", "Loading output ports");
    for (const auto& n : meta["outputPorts"].items()) {
        LoadAndRegisterPort(
            n.key(), n.value(), outputs_by_uuid_, outputs_by_name_);
    }
}

auto Node::getInputPort(const Uuid& uuid) -> Input&
{
    return *inputs_by_uuid_.at(uuid);
}

auto Node::getInputPort(const std::string& name) -> Input&
{
    return *inputs_by_name_.at(name);
}

auto Node::getOutputPort(const Uuid& uuid) -> Output&
{
    return *outputs_by_uuid_.at(uuid);
}

auto Node::getOutputPort(const std::string& name) -> Output&
{
    return *outputs_by_name_.at(name);
}

auto Node::getInputPortsInfo() const -> std::vector<Node::Info>
{

    std::vector<Info> info;
    info.reserve(inputs_by_name_.size());
    for (const auto& n : inputs_by_name_) {
        info.emplace_back(n.first, n.second->uuid());
    }
    return info;
}

auto Node::getOutputPortsInfo() const -> std::vector<Node::Info>
{
    std::vector<Info> info;
    info.reserve(outputs_by_name_.size());
    for (const auto& n : outputs_by_name_) {
        info.emplace_back(n.first, n.second->uuid());
    }
    return info;
}

auto Node::getInputConnections() const -> std::vector<Connection>
{
    std::vector<Connection> cns;
    for (const auto& ip : inputs_by_name_) {
        auto pcns = ip.second->getConnections();
        cns.insert(cns.end(), pcns.begin(), pcns.end());
    }
    return cns;
}

auto Node::getNumberOfInputConnections() const -> size_t
{
    size_t cns{0};
    for (const auto& n : inputs_by_name_) {
        cns += n.second->numConnections();
    }
    return cns;
}

auto Node::getOutputConnections() const -> std::vector<Connection>
{
    std::vector<Connection> cns;
    for (const auto& op : outputs_by_name_) {
        auto pcns = op.second->getConnections();
        cns.insert(cns.end(), pcns.begin(), pcns.end());
    }
    return cns;
}

auto Node::getNumberOfOutputConnections() const -> size_t
{
    size_t cns{0};
    for (const auto& n : outputs_by_name_) {
        cns += n.second->numConnections();
    }
    return cns;
}

auto Node::state() -> Node::State
{
    // TODO: Lock internal state
    if (state_ == State::Updating or state_ == State::Error) {
        return state_;
    }

    // Check state of input ports
    auto queued = stale_;
    for (const auto& ip : inputs_by_name_) {
        auto status = ip.second->state();

        // Can break early if any are waiting
        if (status == Port::State::Waiting) {
            return State::Waiting;
        }

        // Give all ports a chance to be waiting, so keep track
        // of whether any port is queued
        queued |= status == Port::State::Queued;
    }

    // Return port statuses
    if (queued) {
        return State::Ready;
    } else {
        return State::Idle;
    }
}

auto Node::serialize_(bool useCache, const filesystem::path& cacheDir)
    -> Metadata
{
    return Metadata::object();
}

void Node::deserialize_(const Metadata& data, const filesystem::path& cacheDir)
{
}

void Node::update_input_ports_()
{
    for (const auto& p : inputs_by_name_) {
        stale_ |= p.second->update();
    }
}

auto Node::is_stale_() const -> bool
{
    auto stale = stale_;
    for (const auto& p : inputs_by_name_) {
        stale |= p.second->changed();
    }
    return stale;
}

auto Node::has_queued_input_() const -> bool
{
    for (const auto& p : inputs_by_name_) {
        if (p.second->state() == Port::State::Queued) {
            return true;
        }
    }
    return false;
}

void Node::notify_output_ports_(Port::State s)
{
    for (const auto& p : outputs_by_name_) {
        p.second->notify(s);
    }
}

auto Node::update_output_ports_() -> bool
{
    auto res = false;
    for (const auto& p : outputs_by_name_) {
        p.second->setState(Port::State::Idle);
        res |= p.second->update();
    }
    return res;
}

auto smgl::DeregisterNode(const std::string& name) -> bool
{
    return detail::NodeFactoryType::Instance().Deregister(name);
}

auto smgl::CreateNode(const std::string& name) -> std::shared_ptr<Node>
{
    return detail::NodeFactoryType::Instance().CreateObject(name);
}

auto smgl::NodeName(const Node::Pointer& node) -> std::string
{
    if (node == nullptr) {
        throw std::invalid_argument("node is a nullptr");
    }
    auto& n = *node.get();
    return detail::NodeFactoryType::Instance().GetTypeIdentifier(typeid(n));
}

auto smgl::NodeName(const Node* node) -> std::string
{
    if (node == nullptr) {
        throw std::invalid_argument("node is a nullptr");
    }
    return detail::NodeFactoryType::Instance().GetTypeIdentifier(typeid(*node));
}

auto smgl::IsRegistered(const std::string& name) -> bool
{
    return detail::NodeFactoryType::Instance().IsRegistered(name);
}

auto smgl::IsRegistered(const Node::Pointer& node) -> bool
{
    if (node == nullptr) {
        throw std::invalid_argument("node is a nullptr");
    }
    auto& n = *node.get();
    return detail::NodeFactoryType::Instance().IsRegistered(typeid(n));
}

auto smgl::IsRegistered(const Node* node) -> bool
{
    if (node == nullptr) {
        throw std::invalid_argument("node is a nullptr");
    }
    return detail::NodeFactoryType::Instance().IsRegistered(typeid(*node));
}