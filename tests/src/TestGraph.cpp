#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <functional>
#include <stdexcept>
#include <typeinfo>
#include <vector>

#include "smgl/Graph.hpp"
#include "smgl/Graphviz.hpp"
#include "smgl/Metadata.hpp"
#include "smgl/TestLib.hpp"
#include "smgl/filesystem.hpp"

using namespace smgl;
namespace fs = smgl::filesystem;

inline std::string LoadCachedValue(const fs::path& p, const std::string& uuid)
{
    auto m = LoadMetadata(p);
    fs::path cacheDir = m["cacheDir"].get<std::string>();
    if (cacheDir.is_relative()) {
        cacheDir = p.parent_path() / cacheDir;
    }
    auto valuePath =
        m["nodes"][uuid]["data"]["cacheFile"].get<std::string>();
    std::ifstream f((cacheDir / uuid / valuePath).string());
    std::string res;
    std::getline(f, res);
    return res;
}

TEST(Graph, BasicGraph)
{
    // Setup nodes
    using SourceNode = test::ClassWrapperNode<int>;
    using SumOpNode = test::AdditionNode<int>;
    using SubOpNode = test::SubtractionNode<int>;

    auto val1 = std::make_shared<SourceNode>();
    auto val2 = std::make_shared<SourceNode>();
    auto val4 = std::make_shared<SourceNode>();
    auto sumOp = std::make_shared<SumOpNode>();
    auto subOp = std::make_shared<SubOpNode>();

    // Make list of nodes
    Graph graph;
    graph.insertNode(val1);
    graph.insertNode(val2);
    graph.insertNode(val4);
    graph.insertNode(sumOp);
    graph.insertNode(subOp);

    // Init value nodes
    val1->set(1);
    val2->set(2);
    val4->set(4);

    // 1 + 2
    connect(val1->get, sumOp->lhs);
    connect(val2->get, sumOp->rhs);

    // 4 - (1 + 2)
    connect(val4->get, subOp->lhs);
    connect(sumOp->result, subOp->rhs);

    // Test init
    EXPECT_EQ(val1->get(), 0);
    EXPECT_EQ(val2->get(), 0);
    EXPECT_EQ(val4->get(), 0);
    EXPECT_EQ(sumOp->result(), 0);
    EXPECT_EQ(subOp->result(), 0);

    // Update all nodes
    graph.update();

    // Test results
    EXPECT_EQ(val1->get(), 1);
    EXPECT_EQ(val2->get(), 2);
    EXPECT_EQ(val4->get(), 4);
    EXPECT_EQ(sumOp->result(), 3);
    EXPECT_EQ(subOp->result(), 1);

    // Change source nodes
    val1->set(-1);
    val2->set(-2);
    val4->set(-4);

    // Update all nodes
    graph.update();

    // Test results
    EXPECT_EQ(val1->get(), -1);
    EXPECT_EQ(val2->get(), -2);
    EXPECT_EQ(val4->get(), -4);
    EXPECT_EQ(sumOp->result(), -3);
    EXPECT_EQ(subOp->result(), -1);
}

TEST(Graph, ComplexGraph)
{
    // Setup nodes + graph
    using SourceNode = test::PassThroughNode<int>;
    auto a = std::make_shared<SourceNode>(3);
    auto b = std::make_shared<SourceNode>(5);
    auto c = std::make_shared<SourceNode>(6);
    auto d = std::make_shared<SourceNode>(4);
    auto e = std::make_shared<SourceNode>(6);
    auto final = std::make_shared<SourceNode>(0);

    using SumOp = test::AdditionNode<int>;
    using SubOp = test::SubtractionNode<int>;
    auto a0 = std::make_shared<SumOp>();
    auto a1 = std::make_shared<SumOp>();
    auto a2 = std::make_shared<SumOp>();
    auto a3 = std::make_shared<SumOp>();
    auto s0 = std::make_shared<SubOp>();
    auto s1 = std::make_shared<SubOp>();

    // Build graph
    Graph graph;
    graph.insertNodes(a, b, c, d, e, a0, a1, a2, a3, s0, s1, final);

    // Connections
    // a0 srcs
    connect(b->get, a0->lhs);
    connect(c->get, a0->rhs);
    // a1 srcs
    connect(a0->result, a1->lhs);
    connect(d->get, a1->rhs);
    // a2 srcs
    connect(s0->result, a2->lhs);
    connect(s1->result, a2->rhs);
    // a3 srcs
    connect(a2->result, a3->lhs);
    connect(a1->result, a3->rhs);
    // s0 srcs
    connect(a->get, s0->lhs);
    connect(a0->result, s0->rhs);
    // s1 srcs
    connect(a1->result, s1->lhs);
    connect(e->get, s1->rhs);
    // final source
    connect(a3->result, final->set);

    // Confirm init
    EXPECT_EQ(final->get(), 0);

    // Update graph and check final value
    graph.update();
    EXPECT_EQ(final->get(), 16);

    // Make a change to the inputs and check output
    b->set(1);
    c->set(1);
    graph.update();
    EXPECT_EQ(final->get(), 7);
}

TEST(Graph, BasicCachingGraph)
{
    // Setup nodes
    using SourceNode = test::ClassWrapperNode<std::string>;
    using CacheNode = test::StringCachingNode;

    // Caching and serialization requires node registration
    RegisterNodes(
        SMGL_NODE(smgl::test::ClassWrapperNode<std::string>),
        SMGL_NODE(smgl::test::StringCachingNode));

    // Set cache file
    fs::path cacheFile{"TestGraph_BasicCachingGraph.json"};

    // Build graph
    Graph graph;
    graph.setEnableCache(true);
    graph.setCacheFile(cacheFile);

    // Cleanup old cache dir
    auto cacheDir = graph.cacheDir();
    if (fs::exists(cacheDir)) {
        for (const auto& entry : fs::directory_iterator(cacheDir)) {
            fs::remove_all(entry);
        }
    }

    // Create nodes
    auto src = graph.insertNode<SourceNode>();

    auto cache = std::make_shared<CacheNode>();
    std::string uuid("00000000-1111-2222-3333-444444444444");
    cache->setUuid(Uuid::FromString(uuid));
    graph.insertNode(cache);

    // Connect nodes
    src->get >> cache->value;

    // Post a starting value
    src->set("Starting value");
    graph.update();

    // Check that the cached value matches
    EXPECT_EQ(LoadCachedValue(cacheFile, uuid), src->get());

    // Post an update
    src->set("Second value");
    graph.update();

    // Check that the cached value matches
    EXPECT_EQ(LoadCachedValue(cacheFile, uuid), src->get());

    // Post an update we don't want cached
    src->set("Shouldn't be cached in StringCacheNode");
    graph.setEnableCache(false);
    graph.update();

    // Check that the cached value matches
    EXPECT_NE(LoadCachedValue(cacheFile, uuid), src->get());

    // Cleanup registration
    DeregisterNode<SourceNode>();
    DeregisterNode<CacheNode>();
}

TEST(Graph, SerializationDeserialization)
{
    // Setup nodes
    using SourceNode = test::ClassWrapperNode<int>;
    using SumOpNode = test::AdditionNode<int>;

    // Caching and serialization requires node registration
    RegisterNodes(
        SMGL_NODE(smgl::test::ClassWrapperNode<int>),
        SMGL_NODE(smgl::test::AdditionNode<int>));

    // Create nodes
    auto lhs = std::make_shared<SourceNode>();
    auto rhs = std::make_shared<SourceNode>();
    auto sumOp = std::make_shared<SumOpNode>();

    // Build graph
    Graph g;
    g.insertNodes(lhs, rhs, sumOp);

    // Setup connections
    lhs->set(1);
    rhs->set(1);
    connect(lhs->get, sumOp->lhs);
    connect(rhs->get, sumOp->rhs);

    // Compute result
    g.update();

    // Serialize the graph
    fs::path graphFile{"TestGraph_SerializationDeserialization.json"};
    Graph::Save(graphFile, g);

    // Deserialize the graph
    auto gClone = Graph::Load(graphFile);

    // Check graph equality
    EXPECT_EQ(gClone.uuid(), g.uuid());

    // Check LHS
    Node::Pointer nodeClone;
    EXPECT_NO_THROW(nodeClone = gClone[lhs->uuid()]);
    auto lhsClone = std::dynamic_pointer_cast<SourceNode>(nodeClone);
    EXPECT_EQ(lhsClone->get(), lhs->get());

    // Check RHS
    EXPECT_NO_THROW(nodeClone = gClone[rhs->uuid()]);
    auto rhsClone = std::dynamic_pointer_cast<SourceNode>(nodeClone);
    EXPECT_EQ(rhsClone->get(), rhs->get());

    // Check SumOp
    EXPECT_NO_THROW(nodeClone = gClone[sumOp->uuid()]);
    auto sumClone = std::dynamic_pointer_cast<SumOpNode>(nodeClone);
    EXPECT_EQ(sumClone->result(), sumOp->result());

    DeregisterNode<SourceNode>();
    DeregisterNode<SumOpNode>();
}

TEST(Graph, CheckRegistration)
{
    // type aliases
    using SourceNode = test::ClassWrapperNode<int>;
    using SumOpNode = test::AdditionNode<int>;

    // Register nodes
    RegisterNodes(
        SMGL_NODE(smgl::test::ClassWrapperNode<int>),
        SMGL_NODE(smgl::test::AdditionNode<int>));

    // Setup graph
    Graph g;

    // Add nodes to graph
    g.insertNode<SourceNode>();
    g.insertNode<SumOpNode>();

    // Test the in-memory overload (all registered)
    auto unregistered = Graph::CheckRegistration(g);
    EXPECT_TRUE(unregistered.empty());

    // Write the graph to disk
    fs::path graphFile{"TestGraph_CheckRegistration.json"};
    Graph::Save(graphFile, g);

    // Test the file overload (all registered)
    unregistered = Graph::CheckRegistration(graphFile);
    EXPECT_TRUE(unregistered.empty());

    // Deregister nodes
    DeregisterNode<SourceNode>();
    DeregisterNode<SumOpNode>();

    // Test the in-memory overload (all deregistered). Unregistered types have
    // no source-token key, so the in-memory check falls back to raw RTTI names
    // (mangled on GCC/Clang). Compare against typeid directly rather than
    // hard-coding a compiler-specific spelling.
    using ::testing::UnorderedElementsAre;
    unregistered = Graph::CheckRegistration(g);
    EXPECT_THAT(
        unregistered, UnorderedElementsAre(
                          typeid(SourceNode).name(), typeid(SumOpNode).name()));

    // Test the file overload (all deregistered). The on-disk "type" field still
    // holds the source-token keys written while the nodes were registered.
    unregistered = Graph::CheckRegistration(graphFile);
    EXPECT_THAT(
        unregistered, UnorderedElementsAre(
                          "smgl::test::ClassWrapperNode<int>",
                          "smgl::test::AdditionNode<int>"));
}

TEST(Graph, Scheduling)
{
    // Setup nodes
    using SourceNode = test::ClassWrapperNode<int>;
    using SumOpNode = test::AdditionNode<int>;

    // Build graph
    Graph g;

    // Create nodes
    auto lhs = g.insertNode<SourceNode>();
    auto rhs = g.insertNode<SourceNode>();

    // Generate UUID for our final node so we can identify it
    auto finalID = Uuid::FromString("00000000-1111-2222-3333-444444444444");
    auto sumOp = std::make_shared<SumOpNode>();
    sumOp->setUuid(finalID);
    g.insertNode(sumOp);

    // Setup connections
    lhs->set(1);
    rhs->set(1);
    connect(lhs->get, sumOp->lhs);
    connect(rhs->get, sumOp->rhs);

    // Sum Op must be final node
    auto schedule = Graph::Schedule(g);
    EXPECT_EQ(schedule[2]->uuid(), finalID);
}

TEST(Graph, ImmediateAssignmentRecomputes)
{
    Graph g;
    auto sumOp = g.insertNode<test::AdditionNode<int>>();
    auto sink = g.insertNode<test::ClassWrapperNode<int>>();
    connect(sumOp->result, sink->set);
    sumOp->lhs = 1;
    sumOp->rhs = 1;
    g.update();
    EXPECT_EQ(sink->get(), 2);

    sumOp->lhs = 10;
    g.update();
    EXPECT_EQ(sink->get(), 11);

    sumOp->rhs.post(10, true);
    g.update();
    EXPECT_EQ(sink->get(), 20);
}

namespace
{
struct ThrowingNode : public Node {
    int value{0};
    bool fail{true};
    InputPort<int> in{&value};
    OutputPort<int> out{&value};

    ThrowingNode()
    {
        registerPort("in", in);
        registerPort("out", out);
        compute = [this]() {
            if (fail) {
                throw std::runtime_error("compute failed");
            }
        };
    }
};
}  // namespace

TEST(Graph, RetryAfterComputeThrows)
{
    Graph g;
    auto node = g.insertNode<ThrowingNode>();
    auto sink = g.insertNode<test::ClassWrapperNode<int>>();
    connect(node->out, sink->set);
    node->in = 7;

    EXPECT_THROW(g.update(), std::runtime_error);
    EXPECT_EQ(g.state(), Graph::State::Idle);
    EXPECT_EQ(node->state(), Node::State::Ready);

    // Retry without posting any new values
    node->fail = false;
    EXPECT_EQ(g.update(), Graph::State::Idle);
    EXPECT_EQ(sink->get(), 7);
    EXPECT_EQ(node->state(), Node::State::Idle);
}

namespace
{
struct ThrowingOutputNode : public Node {
    int value{0};
    bool fail{true};
    InputPort<int> in{&value};
    OutputPort<int> out{this, &ThrowingOutputNode::get};

    ThrowingOutputNode()
    {
        registerPort("in", in);
        registerPort("out", out);
    }

    auto get() -> int
    {
        if (fail) {
            throw std::runtime_error("output failed");
        }
        return value;
    }
};
}  // namespace

TEST(Graph, RetryAfterOutputThrows)
{
    Graph g;
    auto node = g.insertNode<ThrowingOutputNode>();
    auto sink = g.insertNode<test::ClassWrapperNode<int>>();
    connect(node->out, sink->set);
    node->in = 7;

    EXPECT_THROW(g.update(), std::runtime_error);
    EXPECT_EQ(node->state(), Node::State::Ready);

    // Retry without posting any new values
    node->fail = false;
    EXPECT_EQ(g.update(), Graph::State::Idle);
    EXPECT_EQ(sink->get(), 7);
    EXPECT_EQ(node->state(), Node::State::Idle);
}

namespace
{
struct HookedSumNode : public Node {
    int a{0};
    int b{0};
    int sum{0};
    std::function<void()> hook;
    InputPort<int> lhs{&a};
    InputPort<int> rhs{&b};
    OutputPort<int> result{&sum};

    HookedSumNode()
    {
        registerPort("lhs", lhs);
        registerPort("rhs", rhs);
        registerPort("result", result);
        compute = [this]() {
            if (hook) {
                hook();
            }
            sum = a + b;
        };
    }
};
}  // namespace

TEST(Graph, AssignmentDuringComputeIsQueued)
{
    Graph g;
    auto node = g.insertNode<HookedSumNode>();
    node->lhs = 1;
    node->rhs = 1;
    node->hook = [&node]() {
        EXPECT_EQ(node->state(), Node::State::Updating);
        node->lhs = 10;
        EXPECT_EQ(node->a, 1);
    };
    g.update();
    EXPECT_EQ(node->sum, 2);
    EXPECT_EQ(node->state(), Node::State::Ready);

    // Assigned value is applied on the next update
    node->hook = nullptr;
    g.update();
    EXPECT_EQ(node->sum, 11);
}

TEST(Graph, StaleNodeRecomputesAfterLoad)
{
    using SumOpNode = test::AdditionNode<int>;
    RegisterNodes(SMGL_NODE(smgl::test::AdditionNode<int>));

    Graph g;
    auto sumOp = g.insertNode<SumOpNode>();
    sumOp->lhs = 1;
    sumOp->rhs = 1;
    g.update();

    // Save with a new input but an old result
    sumOp->lhs = 10;
    fs::path graphFile{"TestGraph_StaleNode.json"};
    Graph::Save(graphFile, g);
    auto stale = Graph::Load(graphFile);
    auto clone = std::dynamic_pointer_cast<SumOpNode>(stale[sumOp->uuid()]);
    EXPECT_EQ(clone->state(), Node::State::Ready);
    stale.update();
    EXPECT_EQ(clone->result(), 11);

    // Up-to-date nodes stay idle
    Graph::Save(graphFile, stale);
    auto fresh = Graph::Load(graphFile);
    EXPECT_EQ(fresh[sumOp->uuid()]->state(), Node::State::Idle);

    // Files from older versions don't have the stale key
    auto meta = LoadMetadata(graphFile);
    meta["nodes"][sumOp->uuid().string()].erase("stale");
    WriteMetadata(graphFile, meta);
    auto legacy = Graph::Load(graphFile);
    EXPECT_EQ(legacy[sumOp->uuid()]->state(), Node::State::Idle);

    DeregisterNode<SumOpNode>();
}

TEST(Graph, NestedNodeUpdateIsIgnored)
{
    Graph g;
    auto node = g.insertNode<HookedSumNode>();
    int calls{0};
    node->hook = [&]() {
        // Limit the recursion if nested updates aren't ignored
        if (++calls < 10) {
            node->update();
        }
    };
    node->lhs = 1;
    g.update();
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(node->sum, 1);
    EXPECT_EQ(node->state(), Node::State::Idle);
}

TEST(Graph, LoadCacheFromOtherDirectory)
{
    using CacheNode = test::StringCachingNode;
    RegisterNodes(SMGL_NODE(smgl::test::StringCachingNode));

    // Graph file is not in the working directory
    fs::path dir{"TestGraph_LoadCacheFromOtherDirectory"};
    fs::remove_all(dir);
    fs::create_directories(dir);

    for (auto type : {CacheType::Subdirectory, CacheType::Adjacent}) {
        Graph g;
        g.setCacheType(type);
        auto node = g.insertNode<CacheNode>();
        node->value = std::string("cached value");
        g.update();
        Graph::Save(dir / "graph.json", g, true);

        // Write the loaded value back out to check it
        auto clone = Graph::Load(dir / "graph.json");
        EXPECT_EQ(clone.cacheType(), type);
        Graph::Save(dir / "clone.json", clone, true);
        auto uuid = node->uuid().string();
        EXPECT_EQ(LoadCachedValue(dir / "clone.json", uuid), "cached value");
    }

    DeregisterNode<CacheNode>();
}

TEST(Graph, LoadCacheFromAbsolutePath)
{
    using CacheNode = test::StringCachingNode;
    RegisterNodes(SMGL_NODE(smgl::test::StringCachingNode));

    fs::path dir{"TestGraph_LoadCacheFromAbsolutePath"};
    fs::remove_all(dir);
    fs::create_directories(dir / "moved");

    Graph g;
    auto node = g.insertNode<CacheNode>();
    node->value = std::string("cached value");
    g.update();
    Graph::Save(dir / "graph.json", g, true);

    // Move the graph file away from its cache
    auto meta = LoadMetadata(dir / "graph.json");
    meta["cacheDir"] = fs::absolute(dir / "graph_cache").string();
    WriteMetadata(dir / "moved" / "graph.json", meta);

    // Write the loaded value back out to check it
    auto clone = Graph::Load(dir / "moved" / "graph.json");
    Graph::Save(dir / "clone.json", clone, true);
    auto uuid = node->uuid().string();
    EXPECT_EQ(LoadCachedValue(dir / "clone.json", uuid), "cached value");

    DeregisterNode<CacheNode>();
}

namespace
{
// Counts loads and stores its value in the cache directory
class LazyNode : public Node
{
public:
    LazyNode() : Node{true}
    {
        registerPort("in", in);
        registerPort("other", other);
        registerPort("out", out);
        compute = [this]() { out_ = in_ + other_; };
        // Looks unused until the node is loaded
        usesCacheDir = [this]() { return out_ != 0; };
    }

    InputPort<int> in{&in_};
    InputPort<int> other{&other_};
    OutputPort<int> out{&out_};
    static int loads;
    static bool assignPorts;

private:
    auto serialize_(bool useCache, const fs::path& dir) -> Metadata override
    {
        Metadata m{{"in", in_}, {"other", other_}, {"out", out_}};
        if (useCache) {
            std::ofstream f((dir / "out.txt").string());
            f << out_;
            m.erase("out");
        }
        return m;
    }

    void deserialize_(const Metadata& m, const fs::path& dir) override
    {
        loads++;
        if (assignPorts) {
            in = m["in"].get<int>();
            other(m["other"].get<int>());
        } else {
            in_ = m["in"].get<int>();
            other_ = m["other"].get<int>();
        }
        if (m.contains("out")) {
            out_ = m["out"].get<int>();
        } else {
            std::ifstream f((dir / "out.txt").string());
            if (not(f >> out_)) {
                throw std::runtime_error("Missing cache");
            }
        }
        // Using a port while loading must not recurse
        out.val();
    }

    int in_{0};
    int other_{0};
    int out_{0};
};
int LazyNode::loads{0};
bool LazyNode::assignPorts{false};

// Saves a two node graph: (1 + 2) -> (3 + 10)
class LazyLoad : public ::testing::Test
{
protected:
    void SetUp() override
    {
        RegisterNode<LazyNode>("LazyNode");
        dir = std::string{"TestGraph_LazyLoad_"} +
              ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(dir);
        fs::create_directories(dir);
        path = dir / "graph.json";

        Graph g;
        auto a = g.insertNode<LazyNode>();
        auto b = g.insertNode<LazyNode>();
        connect(a->out, b->in);
        a->in = 1;
        a->other = 2;
        b->other = 10;
        g.update();
        Graph::Save(path, g, true);
        aID = a->uuid();
        bID = b->uuid();
        LazyNode::loads = 0;
        LazyNode::assignPorts = false;
    }

    void TearDown() override
    {
        LazyNode::assignPorts = false;
        DeregisterNode<LazyNode>();
    }

    void load(LoadMode mode = LoadMode::Lazy)
    {
        g = Graph::Load(path, mode);
        a = std::static_pointer_cast<LazyNode>(g[aID]);
        b = std::static_pointer_cast<LazyNode>(g[bID]);
    }

    fs::path dir;
    fs::path path;
    Uuid aID;
    Uuid bID;
    Graph g;
    std::shared_ptr<LazyNode> a;
    std::shared_ptr<LazyNode> b;
};
}  // namespace

TEST_F(LazyLoad, EagerByDefault)
{
    g = Graph::Load(path);
    EXPECT_EQ(LazyNode::loads, 2);
    EXPECT_TRUE(g[aID]->isLoaded());
}

TEST_F(LazyLoad, LoadsOnOutputRead)
{
    load();
    g.update();
    EXPECT_EQ(LazyNode::loads, 0);

    EXPECT_EQ(b->out.val(), 13);
    EXPECT_EQ(b->out.val(), 13);
    EXPECT_TRUE(b->isLoaded());
    EXPECT_FALSE(a->isLoaded());
    EXPECT_EQ(LazyNode::loads, 1);
}

TEST_F(LazyLoad, ManualLoad)
{
    load();
    a->load();
    a->load();
    EXPECT_TRUE(a->isLoaded());
    EXPECT_EQ(LazyNode::loads, 1);
}

TEST_F(LazyLoad, AssignmentIsNotOverwritten)
{
    load();
    a->in = 5;
    EXPECT_TRUE(a->isLoaded());
    EXPECT_FALSE(b->isLoaded());
    g.update();
    EXPECT_EQ(a->out.val(), 7);
    EXPECT_EQ(b->out.val(), 17);
    EXPECT_EQ(LazyNode::loads, 2);
}

TEST_F(LazyLoad, QueuedValueIsNotOverwritten)
{
    // Also when deserialize_ assigns values with the ports
    for (auto assign : {false, true}) {
        LazyNode::assignPorts = assign;
        load();
        a->in(5);
        a->other(6);
        EXPECT_FALSE(a->isLoaded());
        g.update();
        EXPECT_EQ(a->out.val(), 11);
        EXPECT_EQ(b->out.val(), 21);
        EXPECT_EQ(a->state(), Node::State::Idle);
        EXPECT_EQ(b->state(), Node::State::Idle);
    }
}

TEST_F(LazyLoad, FailedLoadCanBeRetried)
{
    load();
    auto file = dir / "graph_cache" / aID.string() / "out.txt";
    auto moved = dir / "moved.txt";
    fs::rename(file, moved);

    a->in(5);
    EXPECT_THROW(a->out.val(), std::runtime_error);
    EXPECT_THROW(a->in = 6, std::runtime_error);
    EXPECT_THROW(g.update(), std::runtime_error);
    EXPECT_FALSE(a->isLoaded());

    // The queued value is kept
    fs::rename(moved, file);
    g.update();
    EXPECT_EQ(a->out.val(), 7);
    EXPECT_EQ(b->out.val(), 17);
}

TEST_F(LazyLoad, CachedUpdateReusesUnloadedNodes)
{
    load();
    g.setEnableCache(true);
    b->other = 20;
    g.update();
    EXPECT_FALSE(a->isLoaded());
    EXPECT_EQ(LazyNode::loads, 1);

    load(LoadMode::Eager);
    EXPECT_EQ(a->out.val(), 3);
    EXPECT_EQ(b->out.val(), 23);
}

TEST_F(LazyLoad, SaveElsewhereLoadsNodes)
{
    // Different directory
    load();
    fs::create_directories(dir / "copy");
    Graph::Save(dir / "copy" / "graph.json", g, true);
    EXPECT_TRUE(a->isLoaded());

    // Without a cache
    load();
    Graph::Save(dir / "uncached.json", g, false);
    EXPECT_TRUE(a->isLoaded());

    // The copies don't depend on the original
    fs::remove_all(dir / "graph_cache");
    for (const auto& p : {dir / "copy" / "graph.json", dir / "uncached.json"}) {
        path = p;
        load(LoadMode::Eager);
        EXPECT_EQ(b->out.val(), 13);
    }
}

TEST_F(LazyLoad, WorkingDirectoryChange)
{
    load();
    auto cwd = fs::current_path();
    fs::current_path(dir);
    int result{0};
    EXPECT_NO_THROW(result = b->out.val());
    fs::current_path(cwd);
    EXPECT_EQ(result, 13);
}

TEST_F(LazyLoad, WriteDotFileDoesNotLoad)
{
    load();
    WriteDotFile(dir / "graph.dot", g);
    EXPECT_EQ(LazyNode::loads, 0);

    // Labels still show the saved metadata
    std::ifstream f((dir / "graph.dot").string());
    std::string dot{std::istreambuf_iterator<char>(f), {}};
    EXPECT_NE(dot.find("other: 10"), std::string::npos);
}
