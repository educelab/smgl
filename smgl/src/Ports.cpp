#include "smgl/Ports.hpp"

#include "smgl/Node.hpp"

using namespace smgl;

///////////////////////////
///// Port Connection /////
///////////////////////////

void smgl::connect(Output& op, Input& ip)
{
    // op->ip verifies that ports are compatible, so do it first
    op.connect(&ip);
    ip.connect(&op);
}
void smgl::disconnect(Output& op, Input& ip)
{
    op.disconnect(&ip);
    ip.disconnect(&op);
}

void smgl::operator>>(Output& op, Input& ip) { connect(op, ip); }

void smgl::operator<<(Input& ip, Output& op) { connect(op, ip); }

////////////////
///// Port /////
////////////////

Port::Port(Port::State s) : state_{s} {}

void Port::setParent(Node* p) { parent_ = p; }

auto Port::state() const -> Port::State { return state_; }

void Port::setState(State s) { state_ = s; }

void Port::load_parent_()
{
    if (parent_) {
        parent_->load();
    }
}

//////////////////
///// Output /////
//////////////////

Output::Output() : Port(State::Waiting) {}

/////////////////
///// Input /////
/////////////////

Input::Input() : Port(State::Idle) {}

Input::~Input()
{
    if (src_) {
        src_->disconnect(this);
    }
}

auto Input::getConnections() const -> std::vector<Connection>
{
    if (src_) {
        return {{src_->parent_, src_, parent_, const_cast<Input*>(this)}};
    } else {
        return {};
    }
}

auto Input::numConnections() const -> size_t { return (src_) ? 1 : 0; }

auto Input::changed() const -> bool { return changed_; }

auto Input::parent_updating_() const -> bool
{
    return parent_ and parent_->state() == Node::State::Updating;
}

auto Input::parent_loading_() const -> bool
{
    return parent_ and parent_->loading_;
}

void Input::connect(Output* op)
{
    // Inputs only have one source, so sever any existing connection
    if (src_ and src_ != op) {
        auto* old = src_;
        old->disconnect(this);
        disconnect(old);
    }
    src_ = op;
}

void Input::disconnect(Output* op)
{
    if (src_ and src_ == op) {
        src_ = nullptr;
        // The old source can no longer resolve a waiting state
        if (state_ == State::Waiting) {
            state_ = changed_ ? State::Queued : State::Idle;
        }
    }
}

auto Input::operator=(Output& op) -> Input&
{
    smgl::connect(op, *this);
    return *this;
}
