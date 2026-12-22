namespace smgl
{

/////////////////////
///// InputPort /////
/////////////////////

// Must know what object will actually store posted values
template <typename T>
InputPort<T>::InputPort(T* target) : target_{[target](T v) { *target = v; }}
{
}

template <typename T>
InputPort<T>::InputPort(std::function<void(T)> target) : target_{target}
{
}

template <typename T>
template <class Obj, class ObjMemberFn>
InputPort<T>::InputPort(Obj* obj, ObjMemberFn&& fn)
    : target_{[=](T v) { return (*obj.*fn)(v); }}
{
}

template <typename T>
void InputPort<T>::post(const Update<T>& u)
{
    // Values posted while loading are older than anything already queued
    if (pending_ and parent_loading_()) {
        return;
    }
    // TODO: Lock the queue
    queued_update_ = u;
    pending_ = true;
    state_ = State::Queued;
}

template <typename T>
void InputPort<T>::post(T v, bool immediate)
{
    // Don't modify the target while the parent might be using it
    if (not immediate or parent_updating_()) {
        post(Update<T>{v});
        return;
    }
    // Values assigned while loading are older than anything already queued
    if (pending_ and parent_loading_()) {
        target_(v);
        return;
    }
    // Load first so that saved state doesn't overwrite the new value
    load_parent_();
    const auto hadUpdate = pending_;
    auto update = std::move(queued_update_);
    queued_update_ = Update<T>();
    pending_ = false;
    // Stay queued so that the parent node knows it's stale
    changed_ = true;
    state_ = State::Queued;
    try {
        target_(v);
    } catch (...) {
        // Restore the discarded value unless a newer one has been posted
        if (hadUpdate and not pending_) {
            queued_update_ = std::move(update);
            pending_ = true;
        }
        throw;
    }
}

template <typename T>
void InputPort<T>::operator()(const Update<T>& u)
{
    post(u);
}

template <typename T>
void InputPort<T>::operator()(T v, bool immediate)
{
    post(v, immediate);
}

template <typename T>
auto InputPort<T>::operator=(T v) -> InputPort<T>&
{
    post(v, true);
    return *this;
}

template <typename T>
auto InputPort<T>::operator=(Output& op) -> InputPort<T>&
{
    Input::operator=(op);
    return *this;
}

// Update target with most recent compute
template <typename T>
auto InputPort<T>::update() -> bool
{
    // TODO: Lock the queue
    if (not pending_ and not changed_) {
        return false;
    }
    // Load first so that saved state doesn't overwrite the new value
    load_parent_();
    // Clear the queue first so that values posted by target_ aren't lost
    const auto hadUpdate = pending_;
    const auto hadChange = changed_;
    auto update = std::move(queued_update_);
    queued_update_ = Update<T>();
    pending_ = false;
    changed_ = false;
    state_ = State::Idle;
    if (hadUpdate) {
        try {
            target_(update.val);
        } catch (...) {
            // Requeue unless a newer value has been posted
            if (not pending_) {
                queued_update_ = std::move(update);
                pending_ = true;
            }
            changed_ |= hadChange;
            state_ = State::Queued;
            throw;
        }
    }
    return true;
}

template <typename T>
void InputPort<T>::notify(State s)
{
    // Source is recomputing, so any posted value is out of date
    pending_ = false;
    state_ = s;
}

template <typename T>
auto InputPort<T>::serialize() -> Metadata
{
    Metadata m;
    m["uuid"] = uuid_.string();
    // TODO: STATUS
    return m;
}

template <typename T>
void InputPort<T>::deserialize(const Metadata& m)
{
    uuid_ = Uuid::FromString(m["uuid"].get<std::string>());
}

//////////////////////
///// OutputPort /////
//////////////////////

template <typename T, typename... Args>
OutputPort<T, Args...>::~OutputPort()
{
    for (auto& c : connections_) {
        c.second.port->disconnect(this);
    }
}

// Object source: constant
template <typename T, typename... Args>
OutputPort<T, Args...>::OutputPort(T source)
    : source_{[source](Args...) { return source; }}
{
}
// Object source: pointer
template <typename T, typename... Args>
OutputPort<T, Args...>::OutputPort(T* source)
    : source_{[source](Args...) { return *source; }}
{
}

// Member fn source w/optional default arguments
template <typename T, typename... Args>
OutputPort<T, Args...>::OutputPort(
    std::function<T(Args...)> source, Args&&... args)
    : source_{source}, args_{Arguments(std::forward<Args>(args)...)}
{
}

template <typename T, typename... Args>
template <class Obj, class ObjMemberFn>
OutputPort<T, Args...>::OutputPort(Obj* obj, ObjMemberFn&& fn, Args&&... args)
    : source_{[=](Args... a) { return (*obj.*fn)(a...); }}
    , args_{Arguments(std::forward<Args>(args)...)}
{
}

template <typename T, typename... Args>
auto OutputPort<T, Args...>::getConnections() const -> std::vector<Connection>
{
    using ThisType = OutputPort<T, Args...>;
    std::vector<Connection> cns;
    for (const auto& c : connections_) {
        cns.emplace_back(
            parent_, const_cast<ThisType*>(this), c.second.node, c.second.port);
    }
    return cns;
}

template <typename T, typename... Args>
auto OutputPort<T, Args...>::numConnections() const -> size_t
{
    return connections_.size();
}

// Replace the default arguments
template <typename T, typename... Args>
void OutputPort<T, Args...>::setArgs(Args&&... args)
{
    args_ = Arguments(std::forward<Args>(args)...);
}
// Get the most recent value
template <typename T, typename... Args>
auto OutputPort<T, Args...>::val() -> T
{
    load_parent_();
    return run_(args_);
}
template <typename T, typename... Args>
auto OutputPort<T, Args...>::operator()() -> T
{
    return val();
}

// Send queued update to connected input ports
// Note: This is like calling emit() in Qt
template <typename T, typename... Args>
auto OutputPort<T, Args...>::update() -> bool
{
    Update<T> update{val()};
    for (const auto& c : connections_) {
        c.second.port->post(update);
    }
    return connections_.size() > 0;
}

template <typename T, typename... Args>
void OutputPort<T, Args...>::notify(State s)
{
    for (const auto& c : connections_) {
        c.second.port->notify(s);
    }
}

template <typename T, typename... Args>
auto OutputPort<T, Args...>::serialize() -> Metadata
{
    Metadata m;
    m["uuid"] = uuid_.string();
    return m;
}

template <typename T, typename... Args>
void OutputPort<T, Args...>::deserialize(const Metadata& m)
{
    uuid_ = Uuid::FromString(m["uuid"].get<std::string>());
}

// Redirection functions for calling with default args
template <typename T, typename... Args>
template <std::size_t... Is>
auto OutputPort<T, Args...>::run_(
    std::tuple<Args...>& tup, std::index_sequence<Is...>) -> T
{
    return source_(std::get<Is>(tup)...);
}

template <typename T, typename... Args>
auto OutputPort<T, Args...>::run_(std::tuple<Args...>& tup) -> T
{
    return run_(tup, std::index_sequence_for<Args...>{});
}

template <typename T, typename... Args>
void OutputPort<T, Args...>::connect(Input* ip)
{
    if (typeid(*ip) != typeid(InputPort<T>)) {
        throw bad_connection("Ports not of same type");
    }
    auto typedIP = static_cast<InputPort<T>*>(ip);
    connections_[ip->uuid()] = {ip->parent_, typedIP};
    if (state_ == State::Idle) {
        Update<T> update{val()};
        typedIP->post(update);
    }
}

template <typename T, typename... Args>
void OutputPort<T, Args...>::disconnect(Input* ip)
{
    if (connections_.erase(ip->uuid()) == 0) {
        // TODO: Throw error?
    }
}

}  // namespace smgl
