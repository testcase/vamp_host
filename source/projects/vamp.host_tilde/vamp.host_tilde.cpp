/// @file
///	@ingroup 	minexamples
///	@copyright	Copyright 2018 The Min-DevKit Authors. All rights reserved.
///	@license	Use of this source code is governed by the MIT License found in the License.md file.
///

#include "c74_min.h"
#include "vamp.hpp"
#include <vamp-hostsdk/PluginHostAdapter.h>
#include <vamp-hostsdk/PluginInputDomainAdapter.h>
#include <vamp-hostsdk/PluginSummarisingAdapter.h>
#include <vamp-hostsdk/PluginLoader.h>
#include <algorithm>
#include "running_stats.h"

using namespace c74::min;
using Vamp::Plugin;
using Vamp::PluginHostAdapter;
using Vamp::RealTime;
using Vamp::HostExt::PluginLoader;
using Vamp::HostExt::PluginWrapper;
using Vamp::HostExt::PluginInputDomainAdapter;
using Vamp::HostExt::PluginSummarisingAdapter;
static double
toSeconds(const RealTime &time);

#define IS_NUMBER(x) ((x.type() == message_type::float_argument) || (x.type() == message_type::int_argument))

static double
toSeconds(const RealTime &time)
{
    return time.sec + double(time.nsec + 1) / 1000000000.0;
}

// ---- raw dictionary emission -------------------------------------------
//
// All outgoing dictionaries follow the ownership pattern proven by mlmat's
// modal stack: nested dictionaries are raw dictionary_new() objects donated
// to their parent with dictionary_appenddictionary (the parent owns them
// from then on -- we never free them), and the top-level dictionary of each
// emission is registered under a fresh unique name for the "dictionary
// <name>" message convention, then released with dictobj_release() after the
// synchronous send -- the receiving [dict] retains it by name during the
// send, so it lives exactly as long as the receiver holds it and unregisters
// itself when the last reference goes away. Nothing is wrapper-freed.
//
// The previous min::dict-based pattern (every dictionary a registered
// dict{symbol(true)} whose wrapper destructor called object_free()) froze
// Max at the first plug: object_free() on a registered dictionary
// unregisters and tears it down immediately (ext_dictobj.h), so each nested
// child was destroyed a second time when its parent's entry list was
// cleared. The second free ran on recycled memory and its entry-list mutex
// never released -- the stackshot's endless __psynch_mutexwait inside
// linklist_clear under the getinfo teardown.

// Create a fresh dictionary registered under a unique name, ready to be
// built and sent as "dictionary <name>".
static c74::max::t_dictionary*
dict_emit_new(c74::max::t_symbol*& name)
{
    c74::max::t_dictionary* d = c74::max::dictionary_new();
    return c74::max::dictobj_register(d, &name);
}

// Append a freshly created child dictionary under key and return it. The
// child is owned by the parent from here on and is never freed by us.
static c74::max::t_dictionary*
dict_store_sub(c74::max::t_dictionary* parent, c74::max::t_symbol* key)
{
    c74::max::t_dictionary* sub = c74::max::dictionary_new();
    c74::max::dictionary_appenddictionary(parent, key, reinterpret_cast<c74::max::t_object*>(sub));
    return sub;
}

// Numeric-index keys, matching the old min dict[i] addressing ("0", "1"...).
static c74::max::t_symbol*
dict_index_key(long index)
{
    return c74::max::gensym(std::to_string(index).c_str());
}

static void
dict_append_sym(c74::max::t_dictionary* d, const char* key, const std::string& value)
{
    c74::max::dictionary_appendsym(d, c74::max::gensym(key), c74::max::gensym(value.c_str()));
}

static void
dict_append_float(c74::max::t_dictionary* d, const char* key, double value)
{
    c74::max::dictionary_appendfloat(d, c74::max::gensym(key), value);
}

static void
dict_append_long(c74::max::t_dictionary* d, const char* key, long value)
{
    c74::max::dictionary_appendlong(d, c74::max::gensym(key), value);
}


enum Verbosity {
    PluginIds,
    PluginOutputIds,
    PluginInformation,
    PluginInformationDetailed
};


class vamp_host : public object<vamp_host> {
public:
    MIN_DESCRIPTION	{"Load and use vamp plugins."};
    MIN_TAGS		{"analysis"};
    MIN_AUTHOR		{"Todd Ingalls"};
    MIN_RELATED		{"vst~"};

    MIN_DISCUSSION	{"Runs a named buffer~ through any installed Vamp audio analysis plugin and reports the results as dictionaries. Load with plug -- the plugins message lists the installed plugin keys, and getinfo reports the loaded plugin's identifier, parameters and outputs. bang analyzes the whole buffer in block_size chunks and sends one dictionary out the left outlet keyed by output identifier: each feature carries timestamp and duration in seconds, an optional label, and its values. Every plugin is loaded through the ADAPT_ALL adapters: frequency-domain plugins get windowed spectra (the transform is bqfft, vDSP on macOS, matching KissFFT's unscaled conventions exactly, so results are identical to the classic KissFFT host), differing channel counts and step sizes are adapted, and outputs are summarised when enable_summary is on. stats or a query dictionary reports running statistics (mean, min, max, variance, stddev, skewness, kurtosis) over ranges for every output. setparam and getparam edit parameters by identifier. The plugin is always instantiated at the buffer's own sample rate, so analysis of a buffer recorded at another rate is pitch-correct."};

    inlet<>  input	{ this, "configuration and processing input" };
    outlet<> analysis	{ this, "(dictionary) output dictionary containing analysis of buffer" };
    outlet<> pluginfo    { this, "outputs in response to queries or stats" };

    
    argument<symbol> m_name_arg {this, "buffer-name", "Initial buffer~ from which to read.",
        MIN_ARGUMENT_FUNCTION {
            
            m_buffer.set(arg);
            
        } 
    };
    
    argument<symbol> m_plug_arg {this, "plug-name", "Initial plug-in to load.",
        MIN_ARGUMENT_FUNCTION {
            //load_plug(arg);
            plug(arg);
        }
    };
    
    buffer_reference m_buffer { this,
        MIN_FUNCTION {
            return {};
        }
    };
    
    attribute<int> block_size { this, "block_size", 1024,
        description {
            "Block size for processing. -1 means use whole buffer size"
        }
    };
    
    attribute<bool> enable_summary { this, "enable_summary", true,
        description {
            "Enable statistical summary of features"
        }
    };
    
    attribute<double> step_delta {this, "step_delta", .001,
        
        description {
            "For stats"
        }
    };
    
    attribute<bool> autoinfo {this, "autoinfo", true,
        
        description {
            "By default info is output when a new plugin is loaded. You can turn this off."
        }
    };
    
    
    
    message<> dictionary { this, "dictionary",
        MIN_FUNCTION {
            // The inbound dictionary arrives either as a registered name
            // (a Max dict object's outlet) or as a dictionary atom
            // (min-devkit-style senders). Retain whichever form arrives and
            // release it below -- never freeing a dictionary owned by the
            // sender.
            const c74::max::t_atom* a0 = static_cast<const c74::max::t_atom*>(&args[0]);
            c74::max::t_dictionary* src = nullptr;

            if (c74::max::atomisdictionary(const_cast<c74::max::t_atom*>(a0))) {
                src = static_cast<c74::max::t_dictionary*>(c74::max::atom_getobj(const_cast<c74::max::t_atom*>(a0)));
                if (src) {
                    c74::max::object_retain(reinterpret_cast<c74::max::t_object*>(src));
                }
            } else {
                symbol dict_name { args[0] };
                src = c74::max::dictobj_findregistered_retain(static_cast<c74::max::t_symbol*>(dict_name));
            }

            if (!src) {
                cerr << "not a valid dictionary" << endl;
                return {};
            }

            if(m_feature_vec.empty()) {
                cerr << "no features to summarize" << endl;
                goto out;
            }

            {
                buffer_lock<false> b {m_buffer};

                long numkeys = 0;
                c74::max::t_symbol **keys = NULL;

                if (c74::max::dictionary_getkeys_ordered(src, &numkeys, &keys) != c74::max::MAX_ERR_NONE) {
                    cerr << "error parsing dictionary" << endl;
                    goto out;
                }

                {
                    c74::max::t_symbol* name = c74::max::symbol_unique();
                    c74::max::t_dictionary* summary_dict = dict_emit_new(name);
                    bool ok = true;

                    for(auto i=0; i<numkeys; i++){
                        // each entry's value is itself a dictionary naming
                        // the range to summarize: a timestamp and a duration
                        c74::max::t_object* subobj = nullptr;
                        double start = 0.0;
                        double end = 0.0;

                        if (c74::max::dictionary_getdictionary(src, keys[i], &subobj) != c74::max::MAX_ERR_NONE) {
                            cerr << "entry is not a dictionary" << endl;
                            ok = false;
                            break;
                        }
                        c74::max::t_dictionary* query_dict = reinterpret_cast<c74::max::t_dictionary*>(subobj);

                        if (c74::max::dictionary_getfloat(query_dict, c74::max::gensym("timestamp"), &start) != c74::max::MAX_ERR_NONE) {
                            cerr << "timestamp must be a number" << endl;
                            ok = false;
                            break;
                        }

                        double duration = 0.0;
                        if (c74::max::dictionary_getfloat(query_dict, c74::max::gensym("duration"), &duration) != c74::max::MAX_ERR_NONE) {
                            cerr << "duration must be a number" << endl;
                            ok = false;
                            break;
                        }

                        if(duration == 0.0){
                            end = b.length_in_seconds();
                        } else {
                            end = start + duration;
                        }

                        c74::max::t_dictionary* stats_dict = c74::max::dictionary_new();
                        stats_range(stats_dict, start, end);
                        c74::max::dictionary_appenddictionary(summary_dict, keys[i], reinterpret_cast<c74::max::t_object*>(stats_dict));
                    }

                    if (ok) {
                        pluginfo.send("stats", "dictionary", symbol(name));
                    }
                    c74::max::dictobj_release(summary_dict);
                }

                if(keys) {
                    c74::max::dictionary_freekeys(src, numkeys, keys);
                }
            }

        out:
            // release the inbound reference without unregistering a
            // dictionary still owned by its sender
            if (c74::max::dictobj_namefromptr(src)) {
                c74::max::dictobj_release(src);
            } else {
                c74::max::object_free(reinterpret_cast<c74::max::t_object*>(src));
            }

            return {};

        }
    };
    

    message<> stats {this, "stats", "Get stats of features",
        
        MIN_FUNCTION {
            
            if(m_feature_vec.empty()) {
                cerr << "no features to summarize" << endl;
                return {};
            }
            buffer_lock<false> b {m_buffer};
    
            c74::max::t_symbol* name = c74::max::symbol_unique();
            c74::max::t_dictionary* summary_dict = dict_emit_new(name);

            if(args.size() == 0) {
                c74::max::t_dictionary* stats_dict = c74::max::dictionary_new();
                stats_buffer(stats_dict);
                c74::max::dictionary_appenddictionary(summary_dict, dict_index_key(0), reinterpret_cast<c74::max::t_object*>(stats_dict));
            } else if ( (args.size() % 2) == 0) {
                
                if (!std::all_of(args.cbegin(), args.cend(), [](auto x){ return (x.type() == message_type::float_argument) || (x.type() == message_type::int_argument); })) {
                    cerr << "all arguments to summary should be numbers" << endl;
                    c74::max::dictobj_release(summary_dict);
                    return {};
                }
                
                for(auto i=0;i<args.size();i+=2) {
                    double start = args[i];
                    double end = args[i+1];
                    c74::max::t_dictionary* stats_dict = c74::max::dictionary_new();
                    stats_range(stats_dict, start, end);
                    c74::max::dictionary_appenddictionary(summary_dict, dict_index_key(i/2), reinterpret_cast<c74::max::t_object*>(stats_dict));
                }
            
            } else {
                cerr << "args to summary should be pairs of start and end points";
                c74::max::dictobj_release(summary_dict);
                return {};
            }
            
            pluginfo.send("stats", "dictionary", symbol(name));
            c74::max::dictobj_release(summary_dict);
            
            return {};
        }
        
        
    };
    
    message<> setparam {this, "setparam", "Set parameter",
        MIN_FUNCTION {
            if(m_plugin) {
                bool param_exists = false;
                Plugin::ParameterList params = m_plugin->getParameterDescriptors();
                
                string param = args[0];
                double value = args[1];
                //check if param exist
                for(Plugin::ParameterList::iterator it = params.begin();it!=params.end();++it) {
                    Plugin::ParameterDescriptor desc = *it;
                    if(desc.identifier == param) {
                        param_exists = true;
                        break;
                    }
                }
                
                if(!param_exists) {
                    cerr << "parameter with that name does not exist" << endl;
                     goto out;
                }
                
                m_plugin->setParameter(param, value);
         
            } else {
                cerr << "no vamp plugin loaded" << endl;
            }
        out:
            return {};
        }
    };
    
    message<> getparam {this, "getparam", "Get parameter",
        MIN_FUNCTION {
            if(m_plugin) {
                bool param_exists = false;
                string param = args[0];
                
              
                Plugin::ParameterList params = m_plugin->getParameterDescriptors();
 
                //check if param exist
                for(Plugin::ParameterList::iterator it = params.begin();it!=params.end();++it) {
                    Plugin::ParameterDescriptor desc = *it;
                    if(desc.identifier == param) {
                        param_exists = true;
                        break;
                    }
                }
                
                if(!param_exists) {
                    cerr << "parameter with that name does not exist" << endl;
                    goto out;
                }

                float val = m_plugin->getParameter(param);
                pluginfo.send("param", param, val);
         
            } else {
                cerr << "no vamp plugin loaded" << endl;
            }
        out:
            return {};
            
        }
    };
    
    

    message<> plug {this, "plug", "Load plugin by name",
        MIN_FUNCTION {
            string plug = args[0];
            
            load_plug(plug);

            pluginfo.send("plug", m_plugid);
            if(autoinfo) {
                
                getinfo();
            }
            
            m_feature_vec.clear();//clear feature
            
            return {};
        }
    };
    
    message<> getprograms { this, "getprograms", "Report the loaded plugin's programs out the right outlet as a programs dictionary message",
        
        MIN_FUNCTION {
            if(m_plugin) {
                Plugin::ProgramList programs = m_plugin->getPrograms();

                c74::max::t_symbol* name = c74::max::symbol_unique();
                c74::max::t_dictionary* program_dict = dict_emit_new(name);

                for(auto i=0;i<programs.size();i++) {
                    c74::max::dictionary_appendsym(program_dict, dict_index_key(i), c74::max::gensym(programs[i].c_str()));
                }

                pluginfo.send("programs", "dictionary", symbol(name));
                c74::max::dictobj_release(program_dict);

            } else {
                cerr << "no vamp plugin loaded" << endl;
            }
            
            return {};
        }
        
    };

    
    message<> getinfo { this, "getinfo", "Get info",
        MIN_FUNCTION {
            if(m_plugin) {

                c74::max::t_symbol* name = c74::max::symbol_unique();
                c74::max::t_dictionary* infodict = dict_emit_new(name);

                dict_append_sym(infodict, "identifier", m_plugin->getIdentifier());
                dict_append_sym(infodict, "name", m_plugin->getName());
                dict_append_long(infodict, "api", (long)m_plugin->getVampApiVersion());
                dict_append_sym(infodict, "description", m_plugin->getDescription());
                dict_append_sym(infodict, "maker", m_plugin->getMaker());
                dict_append_sym(infodict, "copyright", m_plugin->getCopyright());
                dict_append_long(infodict, "version", m_plugin->getPluginVersion());
                
                
                c74::max::t_dictionary* param_dict = dict_store_sub(infodict, c74::max::gensym("params"));
                from_params(param_dict);
                
                c74::max::t_dictionary* output_dict = dict_store_sub(infodict, c74::max::gensym("outputs"));
                from_outputs(output_dict);
                
                

                pluginfo.send("info", "dictionary", symbol(name));
                c74::max::dictobj_release(infodict);
            } else {
                cerr << "no vamp plugin loaded" << endl;
            }
            return {};
        }
    };
    
    message<> plugins { this, "plugins", "List vamp plugins",
        MIN_FUNCTION {
            PluginLoader *loader = PluginLoader::getInstance();
            
            vector<PluginLoader::PluginKey> plugins = loader->listPlugins();
            
            if(plugins.size() == 0) {
                cerr << "no vamp plugins found" << endl;
            } else {
                for (std::vector<PluginLoader::PluginKey>::iterator it = plugins.begin() ; it != plugins.end(); ++it) {
                    pluginfo.send("plugins", *it);
                }
            }
            
            return {};
        }
    };

    // respond to the bang message to do something
    message<> bang { this, "bang", "Process buffer through plugin",
        MIN_FUNCTION {
            if(m_plugin) {
        
                buffer_lock<false> b {m_buffer};
                
                if(m_plugin->getInputSampleRate() != (float)b.samplerate()) {
                    PluginLoader *loader = PluginLoader::getInstance();
                    //if can't get path assume plug does not exist and generate error.
                    if(loader->getLibraryPathForPlugin(m_plugid).size() == 0) {
                        cerr << "vamp plugin does not exist or can't be found" << endl;
                        return {};
                    }

                    Plugin *plugin = loader->loadPlugin(m_plugid, b.samplerate(), PluginLoader::AdapterFlags::ADAPT_ALL);

                    if(!plugin) {
                        cerr << "failed to load plugin for some reason" << endl;
                        return {};
                    }
                    
                    m_plugin.reset(plugin);
                }

                int buffer_framecount = b.frame_count();
                int channels = b.channel_count();
                int real_block_size = block_size;
                
                if(real_block_size < 0) {
                    real_block_size = buffer_framecount;
                } else if(real_block_size == 0) {
                    real_block_size = 1;
                }
                
                int step_size = real_block_size;
                
                float **plugbuf = new float*[channels];
                for(auto c = 0;c<channels;++c) {
                    plugbuf[c] = new float[real_block_size + 2];
                }
                
                size_t current_block = 0;
                
                m_feature_vec.clear();

                if(b.valid()) {
                    
                    RealTime rt;

                    PluginWrapper *wrapper = 0;
                    RealTime adjustment = RealTime::zeroTime;
                    Plugin::OutputList outputs = m_plugin->getOutputDescriptors();
                    Plugin::FeatureSet features;
   
                    std::map<std::string, c74::max::t_dictionary*> feature_dict_map;
                    std::map<std::string, size_t> feature_dict_indices;
                    c74::max::t_symbol* dict_name = c74::max::symbol_unique();
                    c74::max::t_dictionary* features_dict = dict_emit_new(dict_name);
                

                    if (outputs.empty()) {
                        cerr << "ERROR: Plugin has no outputs!" << endl;
                        c74::max::dictobj_release(features_dict);
                        goto out;
                    }
                    
                    for(auto i=0;i<outputs.size();i++) {
                        feature_dict_map[outputs[i].identifier] = dict_store_sub(features_dict, c74::max::gensym(outputs[i].identifier.c_str()));
                        feature_dict_indices[outputs[i].identifier] = 0;
                    }

                    if (!m_plugin->initialise(channels, step_size, real_block_size)) {
                        cerr << "ERROR: Plugin initialise (channels = " << channels
                             << ", step_size = " << step_size << ", block_size = "
                             << block_size << ") failed." << endl;
                        c74::max::dictobj_release(features_dict);
                        goto out;
                    }
                    
       
                    wrapper = dynamic_cast<PluginWrapper *>(m_plugin.get());
                    if (wrapper) {
                        
                        PluginInputDomainAdapter *ida =
                            wrapper->getWrapper<PluginInputDomainAdapter>();
                        if (ida) adjustment = ida->getTimestampAdjustment();
                    }

                    do {
                        for (auto c = 0; c < channels; ++c) {
                            size_t pos = current_block*real_block_size;
                            for(auto j=0;j<real_block_size;j++) {
                                plugbuf[c][j] = b.lookup(j + pos, c);
                            }
                        }
                            
                        rt = RealTime::frame2RealTime(current_block, b.samplerate());
                            
                        features = m_plugin->process(plugbuf, rt);

                        if(enable_summary) {
                            from_features_summarize(feature_dict_map, feature_dict_indices,m_feature_vec,features, RealTime::realTime2Frame(rt + adjustment, (int)b.samplerate()), (int)b.samplerate() );
                        } else {
                            from_features(feature_dict_map, feature_dict_indices, features, RealTime::realTime2Frame(rt + adjustment, (int)b.samplerate()), (int)b.samplerate() );
                        }
                                                    
                        current_block++;
                        
                    } while ( (buffer_framecount - (current_block*real_block_size)) >  block_size);
                    
                    for (auto c = 0; c < channels; ++c) {
                        size_t pos = current_block*real_block_size;
                        for(auto j=0;j<real_block_size;j++) {
                            if((pos + j) > buffer_framecount) {
                                plugbuf[c][j] = 0.0;
                            } else {
                                plugbuf[c][j] = b.lookup(j + current_block , c);
                            }
                        }
                    }
                    
                    rt = RealTime::frame2RealTime(current_block, b.samplerate());
                    
                    features = m_plugin->getRemainingFeatures();
                    if(!features.empty()) {
                        if(enable_summary) {
                            from_features_summarize(feature_dict_map, feature_dict_indices,m_feature_vec,features, RealTime::realTime2Frame(rt + adjustment, (int)b.samplerate()), (int)b.samplerate() );
                        } else {
                            from_features(feature_dict_map, feature_dict_indices, features, RealTime::realTime2Frame(rt + adjustment, (int)b.samplerate()), (int)b.samplerate() );
                        }
                        
                    }
                    
                    analysis.send("dictionary", symbol(dict_name));
                    c74::max::dictobj_release(features_dict);
                    
                    for(auto i=0;i<channels;i++) {
                        delete plugbuf[i];
                    }
                    
                    delete[] plugbuf;
                    m_plugin->reset();
                }
                
            } else {
                cerr << "no vamp plugin loaded" << endl;
            }
            
           out:
            return {};
        }
    };


    // post to max window == but only when the class is loaded the first time
    message<> maxclass_setup { this, "maxclass_setup",
        MIN_FUNCTION {
            return {};
        }
    };
    
private:
    std::unique_ptr<Plugin> m_plugin { nullptr };
    std::string m_plugid ;
    std::map<std::string, std::vector<Plugin::Feature>> m_feature_vec;
    
    void load_plug (std::string plugname) {
            double sr = 48000.0;
            PluginLoader *loader = PluginLoader::getInstance();
            //if can't get path assume plug does not exist and generate error.
            if(loader->getLibraryPathForPlugin(plugname).size() == 0) {
                cerr << "vamp plugin does not exist or can't be found" << endl;
                return;
            }
            
            buffer_lock<false> b {m_buffer};

            if(b.valid()) {
                sr = b.samplerate();
            }
            
            Plugin *plugin = loader->loadPlugin(plugname, sr, PluginLoader::AdapterFlags::ADAPT_ALL);
            
            if(!plugin) {
                cerr << "failed to load plugin for some reason" << endl;
                return;
            }

            m_plugin.reset(plugin);
            m_plugid = plugname;
            return;
    }
 
    
    
    void from_outputs(c74::max::t_dictionary* output_dict) {
        std::vector<std::string> samp_type = {"one-sample-per-step", "fixed", "variable"};

        Plugin::OutputList outputs = m_plugin->getOutputDescriptors();

        for(Plugin::OutputList::iterator it = outputs.begin();it!=outputs.end();++it) {
            Plugin::OutputDescriptor desc = *it;
            c74::max::t_dictionary* outputdesc_dict = dict_store_sub(output_dict, c74::max::gensym(desc.identifier.c_str()));
            bool binNamesBlank = true;

            dict_append_sym(outputdesc_dict, "name", desc.name);
            dict_append_sym(outputdesc_dict, "description", desc.description);
            dict_append_sym(outputdesc_dict, "unit", desc.unit);
            dict_append_long(outputdesc_dict, "hasFixedBinCount", desc.hasFixedBinCount);
            dict_append_long(outputdesc_dict, "binCount", (long)desc.binCount);

            std::vector<std::string> binNames = desc.binNames;

            //seems like sometimes binNames are empty.

            if(binNames.size() > 0) {
                for(auto i = 0;i<binNames.size();i++) {
                    if(binNames[i].size() > 0) {
                        binNamesBlank = false;
                    }
                }
            }

            if(binNames.size() > 0 && !binNamesBlank) {
                c74::max::t_dictionary* binnames_dict = dict_store_sub(outputdesc_dict, c74::max::gensym("binNames"));
                for(auto i=0;i<binNames.size();i++) {
                    c74::max::dictionary_appendsym(binnames_dict, dict_index_key(i), c74::max::gensym(binNames[i].c_str()));
                }
            }

            dict_append_long(outputdesc_dict, "hasKnownExtents", desc.hasKnownExtents);

            if(desc.hasKnownExtents) {
                dict_append_float(outputdesc_dict, "minValue", desc.minValue);
                dict_append_float(outputdesc_dict, "maxValue", desc.maxValue);
            }

            dict_append_long(outputdesc_dict, "isQuantized", desc.isQuantized);

            if(desc.isQuantized) {
                dict_append_float(outputdesc_dict, "quantizeStep", desc.quantizeStep);
            }


            dict_append_sym(outputdesc_dict, "sampleType", samp_type[desc.sampleType]);
            dict_append_float(outputdesc_dict, "sampleRate", desc.sampleRate);
            dict_append_long(outputdesc_dict, "hasDuration",  desc.hasDuration);
        }
    }

    void from_params(c74::max::t_dictionary* param_dict) {
        Plugin::ParameterList params = m_plugin->getParameterDescriptors();

        for(Plugin::ParameterList::iterator it = params.begin();it!=params.end();++it) {
            Plugin::ParameterDescriptor desc = *it;

            c74::max::t_dictionary* outputdesc = dict_store_sub(param_dict, c74::max::gensym(desc.identifier.c_str()));

            dict_append_sym(outputdesc, "name", desc.name);
            dict_append_sym(outputdesc, "description", desc.description);
            dict_append_sym(outputdesc, "unit", desc.unit);
            dict_append_float(outputdesc, "minValue", desc.minValue);
            dict_append_float(outputdesc, "maxValue", desc.maxValue);
            dict_append_float(outputdesc, "defaultValue", desc.defaultValue);
            dict_append_float(outputdesc, "quantizeStep", desc.quantizeStep);
            dict_append_long(outputdesc, "isQuantized", desc.isQuantized);

            if(desc.isQuantized) {
                std::vector<std::string> valueNames = desc.valueNames;

                if(valueNames.size() != 0) {
                    c74::max::t_dictionary* valuenames = dict_store_sub(outputdesc, c74::max::gensym("valueNames"));
                    int j = 0;
                    for(std::vector<std::string>::iterator stit = valueNames.begin(); stit != valueNames.end(); ++stit) {
                        c74::max::dictionary_appendsym(valuenames, dict_index_key(j++), c74::max::gensym(stit->c_str()));
                    }
                }
                
            }
        }
    }
    
    
    void from_features(std::map<std::string, c74::max::t_dictionary*>& feature_dict_map,
                       std::map<std::string, size_t>& feature_dict_indices,
                       Plugin::FeatureSet& feature_set,
                       int frame, int sr) {

        Plugin::OutputList outputs = m_plugin->getOutputDescriptors();
        
        for (Plugin::FeatureSet::iterator it = feature_set.begin() ; it != feature_set.end(); ++it) {
            Plugin::FeatureList flist = it->second;
            Plugin::OutputDescriptor desc = outputs[it->first];
           
            for(auto i=0;i<flist.size();i++) {
                const Plugin::Feature &f = flist[i];
                static int featureCount = -1;
                RealTime rt;
                bool haveRt = false;
                c74::max::t_dictionary* feature_dict = nullptr; //hold individual feature in feature list

                if (desc.sampleType == Plugin::OutputDescriptor::VariableSampleRate) {
                    rt = f.timestamp;
                    haveRt = true;
                } else if (desc.sampleType == Plugin::OutputDescriptor::FixedSampleRate) {
                    int n = featureCount + 1;
                    if (f.hasTimestamp) {
                        n = int(round(toSeconds(f.timestamp) * desc.sampleRate));
                    }
                    rt = RealTime::fromSeconds(double(n) / desc.sampleRate);
                    haveRt = true;
                    featureCount = n;
                }
    
                if (!haveRt) {
                    rt = RealTime::frame2RealTime(frame, sr);
                }

                size_t pos = feature_dict_indices[desc.identifier];
                feature_dict = dict_store_sub(feature_dict_map[desc.identifier], dict_index_key((long)pos));
                feature_dict_indices[desc.identifier] = pos + 1;

                dict_append_float(feature_dict, "timestamp", std::stod(rt.toString()));
        
                dict_append_long(feature_dict, "hasDuration", f.hasDuration);
                
                if (f.hasDuration) {
                    rt = f.duration;
                    dict_append_float(feature_dict, "duration", std::stod(rt.toString()));
    
                }
                
                if(f.label.size() > 0) {
                    dict_append_sym(feature_dict, "label", f.label);//is this ever not blank?
                }
        
                c74::max::t_dictionary* values_dict = dict_store_sub(feature_dict, c74::max::gensym("values"));
                std::vector<float> values = f.values;
                int v = 0;
                for(std::vector<float>::iterator vit = values.begin();vit != values.end();++vit) {
                    c74::max::dictionary_appendfloat(values_dict, dict_index_key(v++), *vit);
                }

            }
        }
    }
    
    void from_features_summarize(std::map<std::string, c74::max::t_dictionary*>& feature_dict_map,
                                 std::map<std::string, size_t>& feature_dict_indices,
                                 std::map<std::string, std::vector<Plugin::Feature>>& feature_vec,
                                 Plugin::FeatureSet& feature_set,
                                 int frame, int sr) {

        Plugin::OutputList outputs = m_plugin->getOutputDescriptors();
        
        for (Plugin::FeatureSet::iterator it = feature_set.begin() ; it != feature_set.end(); ++it) {
            Plugin::FeatureList flist = it->second;
            Plugin::OutputDescriptor desc = outputs[it->first];
           
            for(auto i=0;i<flist.size();i++) {
                Plugin::Feature &f = flist[i];
                static int featureCount = -1;
                RealTime rt;
                bool haveRt = false;
                c74::max::t_dictionary* feature_dict = nullptr; //hold individual feature in feature list

                if (desc.sampleType == Plugin::OutputDescriptor::VariableSampleRate) {
                    rt = f.timestamp;
                    haveRt = true;
                } else if (desc.sampleType == Plugin::OutputDescriptor::FixedSampleRate) {
                    int n = featureCount + 1;
                    if (f.hasTimestamp) {
                        n = int(round(toSeconds(f.timestamp) * desc.sampleRate));
                    }
                    rt = RealTime::fromSeconds(double(n) / desc.sampleRate);
                    haveRt = true;
                    featureCount = n;
                }
    
                if (!haveRt) {
                    rt = RealTime::frame2RealTime(frame, sr);
                }

                size_t pos = feature_dict_indices[desc.identifier];
                feature_dict = dict_store_sub(feature_dict_map[desc.identifier], dict_index_key((long)pos));
                feature_dict_indices[desc.identifier] = pos + 1;
        
                dict_append_float(feature_dict, "timestamp", std::stod(rt.toString()));
                //adjust feature timestamp to computed
                f.timestamp = rt;
        
                dict_append_long(feature_dict, "hasDuration", f.hasDuration);
                
                if (f.hasDuration) {
                    rt = f.duration;
                    dict_append_float(feature_dict, "duration", std::stod(rt.toString()));
    
                }
                
                if(f.label.size() > 0) {
                    dict_append_sym(feature_dict, "label", f.label);//is this ever not blank?
                }
        
                c74::max::t_dictionary* values_dict = dict_store_sub(feature_dict, c74::max::gensym("values"));
                std::vector<float> values = f.values;
                int v = 0;
                for(std::vector<float>::iterator vit = values.begin();vit != values.end();++vit) {
                    c74::max::dictionary_appendfloat(values_dict, dict_index_key(v++), *vit);
                }

                feature_vec[desc.identifier].push_back(f);

            }
        }
    }
    
    void stats_buffer(c74::max::t_dictionary* summary_dict) {
        
        Plugin::OutputList outputs = m_plugin->getOutputDescriptors();
        buffer_lock<false> b {m_buffer};
        
        dict_append_float(summary_dict, "timestamp", 0.0);
        dict_append_float(summary_dict, "duration", b.length_in_seconds());
        
        for(auto i=0;i<outputs.size();i++) {
            Plugin::OutputDescriptor desc = outputs[i];
            std::string id = desc.identifier;
            if(desc.binCount > 0) {
                std::vector<Plugin::Feature> features = m_feature_vec[id];
                std::vector<running_stats<float>> stats;
                for(auto s=0;s<desc.binCount;s++) {
                    stats.push_back(running_stats<float>());
                }
                
                // this is more complicated than it first appears.
                // i don't want to fiddle around with durations and calculating different segments
                // so going to pretend that the feature is sampled at fixed rate even if it is not to get stats
                if (desc.sampleType == Plugin::OutputDescriptor::VariableSampleRate) {
                    
                    std::vector<Plugin::Feature>::iterator fi = features.begin();
                    // get first timestamp in features
                    Plugin::Feature first = *fi;
                    double start_time = std::stod(first.timestamp.toString());//LOL
                    
                    for(double tstep=start_time;tstep<b.length_in_seconds();tstep+=step_delta) {
                        RealTime rt = RealTime::fromSeconds(tstep);
                        Plugin::Feature f = *fi;
                        Plugin::Feature f2 = *fi;
                        std::vector<Plugin::Feature>::iterator peek = fi;
                        if(++peek != features.end()) {
                            f2 = *peek;
                        } else {
                            f2 = f;
                        }

                        if(rt <= f2.timestamp) {
                            for(auto findex=0;findex<f.values.size();findex++) {
                                stats[findex].add(f.values[findex]);
                            }
                        } else {
                            fi++;
                            for(auto findex=0;findex<f2.values.size();findex++) {
                                stats[findex].add(f2.values[findex]);
                            }
                            
                            if(fi == features.end()){
                                if(tstep<b.length_in_seconds() && fi!=features.end()) {
                                    fi--;
                                    continue;
                                } else {
                                    break;
                                }
                            }
                        }
                    }

                   
                } else if (desc.sampleType == Plugin::OutputDescriptor::FixedSampleRate) {
                    
                    for(auto& f : features) {
                        
                        for(auto findex=0;findex<f.values.size();findex++) {
                            stats[findex].add(f.values[findex]);
                        }
                        
                    }
                    
                }
                
                c74::max::t_dictionary* stats_dict = dict_store_sub(summary_dict, c74::max::gensym(id.c_str()));

                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].mean());
                    }

                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("mean"), res.size(), res.data());
                }
                catch(const std::out_of_range& e) {}
                
                try {
                    
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].min());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("min"), res.size(), res.data());

                }catch(const std::out_of_range& e) {}
                
                try {
                    
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].max());
                    }
            
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("max"), res.size(), res.data());

                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].variance());
                    }
            
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("variance"), res.size(), res.data());

                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].stddev());
                    }
            
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("stddev"), res.size(), res.data());
                
                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].skewness());
                    }
            
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("skewness"), res.size(), res.data());
                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].ex_kurtosis());
                    }
            
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("kurtosis"), res.size(), res.data());
                } catch(const std::out_of_range& e) {}
            }
        }
    }
    
    void stats_range(c74::max::t_dictionary* summary_dict, double start, double end) {
        Plugin::OutputList outputs = m_plugin->getOutputDescriptors();
        buffer_lock<false> b {m_buffer};
        
        if(end <= start ) {
            cerr << " send must be later than start"<< endl;
            return;
        }
        
        if(start >=  b.length_in_seconds()) {
            cerr << " start must be before end of buffer" << endl;
            return;
        }
        
        double start_time = start;
        double end_time = end;
        
        if(end_time > b.length_in_seconds()) {
            end_time = b.length_in_seconds();
        }
        
        dict_append_float(summary_dict, "timestamp", start_time);
        dict_append_float(summary_dict, "duration", end_time - start_time);
        
        for(auto i=0;i<outputs.size();i++) {
            Plugin::OutputDescriptor desc = outputs[i];
            std::string id = desc.identifier;

            if(desc.binCount > 0) {
                std::vector<Plugin::Feature> features = m_feature_vec[id];
                std::vector<running_stats<float>> stats;
                for(auto s=0;s<desc.binCount;s++) {
                    stats.push_back(running_stats<float>());
                }
            
                // this is more complicated than it first appears.
                // i don't want to fiddle around with durations and calculating different segments
                // so going to pretend that the feature is sampled at fixed rate even if it is not to get stats

                if(features.size() == 1) {
                    Plugin::Feature f = features[0];
                    for(auto findex=0;findex<f.values.size();findex++) {
                        stats[findex].add(f.values[findex]);
                    }
                } else {
                    std::vector<Plugin::Feature>::iterator fi = features.begin();

                    Plugin::Feature first = *fi;

                    if( (first.timestamp == RealTime::fromSeconds(0.0)) && (start_time == 0.0)) {
                        ;
                    } else if (RealTime::fromSeconds(start_time) < first.timestamp){
                        ;


                    } else {
                        //find first time stamp after start time
                        while(first.timestamp <= RealTime::fromSeconds(start_time) ) {
                            fi++;
                            first = *fi;
                        }
                        //decrement to start at previous feature
                        fi--;

                    }

                    for(double tstep=start_time;tstep<end_time;tstep+=step_delta) {
                        RealTime rt = RealTime::fromSeconds(tstep);
                        Plugin::Feature f = *fi;
                        Plugin::Feature f2 = *fi;
                        std::vector<Plugin::Feature>::iterator peek = fi;
                        if(++peek != features.end()) {
                            f2 = *peek;
                        } else {
                            f2 = f;
                        }

                        if(rt <= f2.timestamp) {
                            for(auto findex=0;findex<f.values.size();findex++) {
                                stats[findex].add(f.values[findex]);
                            }
                        } else {
                            fi++;
                            for(auto findex=0;findex<f2.values.size();findex++) {
                                stats[findex].add(f2.values[findex]);
                            }
                            if(fi == features.end()){
                                if(tstep<b.length_in_seconds() && fi!=features.end()) {
                                    fi--;
                                    continue;
                                } else {
                                    break;
                                }
                            }
                        }
                    }

                }
                c74::max::t_dictionary* stats_dict = dict_store_sub(summary_dict, c74::max::gensym(id.c_str()));

                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].mean());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("mean"), res.size(), res.data());
                }
                
                catch(const std::out_of_range& e) {}
                
                try {
                    
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].min());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("min"), res.size(), res.data());

                }catch(const std::out_of_range& e) {}
                
                try {
                    
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].max());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("max"), res.size(), res.data());

                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].variance());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("variance"), res.size(), res.data());

                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].stddev());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("stddev"), res.size(), res.data());
                
                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].skewness());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("skewness"), res.size(), res.data());
                } catch(const std::out_of_range& e) {}
                
                try {
                    atoms res;
                    for(auto r=0;r<desc.binCount;r++) {
                        res.push_back(stats[r].ex_kurtosis());
                    }
                    c74::max::dictionary_appendatoms(stats_dict, c74::max::gensym("kurtosis"), res.size(), res.data());
                } catch(const std::out_of_range& e) {}
                
            }
        }
    }
};




MIN_EXTERNAL(vamp_host);


