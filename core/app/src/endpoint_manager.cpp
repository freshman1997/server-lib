#include "app/endpoint_manager.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace yuan::app
{
    namespace
    {
        std::string normalize_host(std::string host)
        {
            return host.empty() ? "0.0.0.0" : std::move(host);
        }

        std::string normalize_protocol(std::string protocol)
        {
            if (protocol.empty()) {
                return "tcp";
            }
            std::transform(protocol.begin(), protocol.end(), protocol.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            return protocol;
        }

        bool is_listening_endpoint(const ServiceEndpoint &endpoint)
        {
            return endpoint.port >= 0 && normalize_protocol(endpoint.protocol) != "internal";
        }

        EndpointKey make_key(const ServiceEndpoint &endpoint)
        {
            return EndpointKey{
                normalize_host(endpoint.host),
                endpoint.port,
                normalize_protocol(endpoint.protocol),
            };
        }

        std::string key_to_string(const EndpointKey &key)
        {
            std::ostringstream out;
            out << key.protocol << "://" << key.host << ":" << key.port;
            return out.str();
        }

        struct EndpointKeyHash
        {
            std::size_t operator()(const EndpointKey &key) const noexcept
            {
                const auto h1 = std::hash<std::string>{}(key.host);
                const auto h2 = std::hash<int>{}(key.port);
                const auto h3 = std::hash<std::string>{}(key.protocol);
                return h1 ^ (h2 << 1U) ^ (h3 << 2U);
            }
        };

        void classify_binding(EndpointBindingPlan &binding)
        {
            if (binding.owners.size() <= 1) {
                binding.strategy = EndpointBindingStrategy::private_bind;
                binding.diagnostic.clear();
                return;
            }

            if (binding.key.port == 0) {
                binding.strategy = EndpointBindingStrategy::private_bind;
                binding.diagnostic.clear();
                return;
            }

            const auto &first_service = binding.owners.front().service_name;
            bool same_service = true;
            std::unordered_set<std::size_t> distinct_workers;
            for (const auto &owner : binding.owners) {
                if (owner.service_name != first_service) {
                    same_service = false;
                }
                distinct_workers.insert(owner.worker_index);
            }

            if (!same_service) {
                binding.strategy = EndpointBindingStrategy::conflict;
                binding.diagnostic = "endpoint conflict across different services on " + key_to_string(binding.key);
                return;
            }

            if (distinct_workers.size() < binding.owners.size()) {
                binding.strategy = EndpointBindingStrategy::conflict;
                binding.diagnostic = "duplicate endpoint binding on the same worker for " + key_to_string(binding.key);
                return;
            }

            binding.strategy = EndpointBindingStrategy::reuse_port;
            binding.diagnostic.clear();
        }
    } // namespace

    const char *to_string(EndpointBindingStrategy strategy) noexcept
    {
        switch (strategy) {
        case EndpointBindingStrategy::private_bind:
            return "private_bind";
        case EndpointBindingStrategy::reuse_port:
            return "reuse_port";
        case EndpointBindingStrategy::conflict:
            return "conflict";
        default:
            return "unknown";
        }
    }

    bool operator==(const EndpointKey &left, const EndpointKey &right) noexcept
    {
        return left.host == right.host && left.port == right.port && left.protocol == right.protocol;
    }

    bool EndpointBindingPlan::valid() const noexcept
    {
        return strategy != EndpointBindingStrategy::conflict;
    }

    bool EndpointBindingPlan::requires_reuse_port() const noexcept
    {
        return strategy == EndpointBindingStrategy::reuse_port;
    }

    bool EndpointPlan::valid() const noexcept
    {
        return diagnostics.empty() &&
               std::all_of(bindings.begin(), bindings.end(), [](const EndpointBindingPlan &b) {
                   return b.valid();
               });
    }

    EndpointPlan EndpointManager::build_plan(const std::vector<WorkerPlan> &workers)
    {
        EndpointPlan plan;
        std::unordered_map<EndpointKey, std::size_t, EndpointKeyHash> key_to_index;

        for (const auto &worker : workers) {
            for (const auto &instance : worker.service_instances) {
                if (!instance.definition) {
                    continue;
                }
                const auto &descriptor = instance.definition->descriptor;
                for (const auto &endpoint : descriptor.endpoints) {
                    if (!is_listening_endpoint(endpoint)) {
                        continue;
                    }
                    const auto key = make_key(endpoint);
                    auto it = key_to_index.find(key);
                    if (it == key_to_index.end()) {
                        const auto idx = plan.bindings.size();
                        key_to_index.emplace(key, idx);
                        EndpointBindingPlan binding;
                        binding.key = key;
                        plan.bindings.push_back(std::move(binding));
                        it = key_to_index.find(key);
                    }

                    plan.bindings[it->second].owners.push_back(EndpointOwner{
                        worker.worker_index,
                        instance.service_index,
                        instance.service_instance_index,
                        instance.service_instance_count,
                        descriptor.name,
                        endpoint.name,
                    });
                }
            }
        }

        for (auto &binding : plan.bindings) {
            classify_binding(binding);
            if (!binding.valid() && !binding.diagnostic.empty()) {
                plan.diagnostics.push_back(binding.diagnostic);
            }
        }

        return plan;
    }

    bool service_instance_requires_reuse_port(const EndpointPlan &plan, const ServiceInstancePlan &instance)
    {
        if (!instance.definition) {
            return false;
        }
        const auto &service_name = instance.definition->descriptor.name;
        for (const auto &binding : plan.bindings) {
            if (!binding.requires_reuse_port()) {
                continue;
            }
            for (const auto &owner : binding.owners) {
                if (owner.service_index == instance.service_index &&
                    owner.service_instance_index == instance.service_instance_index &&
                    owner.service_name == service_name) {
                    return true;
                }
            }
        }
        return false;
    }
} // namespace yuan::app
