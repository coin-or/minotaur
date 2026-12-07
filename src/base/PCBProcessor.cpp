//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2009 - 2025 The Minotaur Team.
//

/**
 * \file PCBProcessor.cpp
 * \brief Define the derived class of NodeProcessor that solves LP
 * or NLP relaxations.
 * \author Ashutosh Mahajan, Argonne National Laboratory
 */
#include <cmath> // for INFINITY

#include "Brancher.h"
#include "CutMan2.h"
#include "Engine.h"
#include "Environment.h"
#include "Handler.h"
#include "Heuristic.h"
#include "Logger.h"
#include "MinotaurConfig.h"
#include "Modification.h"
#include "Node.h"
#include "Option.h"
#include "PCBProcessor.h"
#include "Problem.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "WarmStart.h"
#include "Variable.h"
#include <algorithm>
using namespace Minotaur;

// #define SPEW 1

const std::string PCBProcessor::me_ = "PCBProcessor: ";

PCBProcessor::PCBProcessor(EnvPtr env, EnginePtr engine, HandlerVector handlers, ProblemPtr orig)
  : branches_(0),
    contOnErr_(false),
    cutMan_(0),
    engine_(engine),
    env_(env),
    handlers_(handlers),
    infHand_(0),
    nlpe_(0),
    orig_(orig),   // Initialize orig_
    numSolutions_(0), 
    ws_(0)
{
  oATol_ = env->getOptions()->findDouble("solAbs_tol")->getValue();
  oRTol_ = env->getOptions()->findDouble("solRel_tol")->getValue();
  cutOff_ = env->getOptions()->findDouble("obj_cut_off")->getValue();
  logger_ = env->getLogger();
  presFreq_ = env->getOptions()->findInt("pres_freq")->getValue();
  stats_.bra = 0;
  stats_.inf = 0;
  stats_.opt = 0;
  stats_.prob = 0;
  stats_.proc = 0;
  stats_.ub = 0;
  stats_.tol_err = 0;
}
PCBProcessor::~PCBProcessor()
{
  if(ws_) {
    ws_->decrUseCnt();
    if(0 == ws_->getUseCnt()) {
      delete ws_;
    }
  }
  if(brancher_) {
    delete brancher_;
  }
  if(branches_) {
    delete branches_;
  }
  if(nlpe_) {
  delete nlpe_;
  }
  handlers_.clear();
}

void PCBProcessor::addHeur(HeurPtr h)
{
  heurs_.push_back(h);
}

bool PCBProcessor::foundNewSolution()
{
  return (numSolutions_ > 0);
}

Branches PCBProcessor::getBranches()
{
  ++stats_.bra;
  return branches_;
}

WarmStartPtr PCBProcessor::getWarmStart()
{
  return ws_;
}

bool PCBProcessor::isFeasible_(NodePtr node, ConstSolutionPtr sol,
                               SolutionPoolPtr s_pool, bool& should_prune)
{
  should_prune = false;
  bool is_feas = true;
  double inf_meas = 0.0;
  // Variables required for original constraint/objective evaluation
  const double* x = sol->getPrimal();
  double objval = sol->getObjValue(); // Get LP objective value

#if SPEW
  logger_->msgStream(LogDebug1) << " checking feasibility. Time = " 
    << env_->getTime() << std::endl;
#endif

   // Instead of looping, just create a single call to Problem::isFeasible()
  is_feas=orig_->isFeasible(x, objval, inf_meas);

 

   if(is_feas == true) {
     s_pool->addSolution(sol);
     ++numSolutions_;
     node->setStatus(NodeOptimal);
     ++stats_.opt;
     should_prune = true;
  }
  return is_feas;
}


bool PCBProcessor::presolveNode_(NodePtr node, SolutionPoolPtr s_pool)
{
  ModVector p_mods; // Mods that are applied to the problem
  ModVector r_mods; // Mods that are applied to the relaxation.
  bool is_inf = false;
  int it = 0;
  int max_iter = 1;
  bool cont = true;

#if SPEW
  logger_->msgStream(LogDebug) << me_ << "presolving node. Time = " <<
    env_->getTime() << std::endl;
#endif

  if(presFreq_ < 1 || node->getId() % presFreq_ != 0) {
    return false;
  }
  // TODO: make this more sophisticated: loop several times until no more
  // changes are possible.
  for(it = 0; it < max_iter && true == cont; ++it) {
    ++it;
    for(HandlerIterator h = handlers_.begin();
        h != handlers_.end() && false == is_inf; ++h) {
      is_inf = (*h)->presolveNode(relaxation_, node, s_pool, p_mods, r_mods);
      for(ModificationConstIterator m_iter = p_mods.begin();
          m_iter != p_mods.end(); ++m_iter) {
        node->addPMod(*m_iter);
      }
      for(ModificationConstIterator m_iter = r_mods.begin();
          m_iter != r_mods.end(); ++m_iter) {
        node->addRMod(*m_iter);
      }
      if((p_mods.size() == 0 && r_mods.size() == 0) || true == is_inf) {
        cont = false;
      }
      p_mods.clear();
      r_mods.clear();
    }
  }

  if(is_inf) {
    node->setStatus(NodeInfeasible);
    ++stats_.inf;
  }

  return is_inf;
}

void PCBProcessor::process(NodePtr node, RelaxationPtr rel,
                           SolutionPoolPtr s_pool)
{
  bool should_prune = true;
  bool should_resolve;
  bool sol_found = false;
  DoubleVector *debug_sol = 0;
  bool debug_feas;
  BrancherStatus br_status;
  ConstSolutionPtr sol;
  ModVector mods;
  SeparationStatus sep_status = SepaContinue;
  int iter = 0, error;
  int parid=(node->getId()==0)?-1:node->getParent()->getId();

  ++stats_.proc;
  relaxation_ = rel;
  numSolutions_ = 0;
  if(branches_) {
    delete branches_;
    branches_ = 0;
  }

  debug_sol = relaxation_->getDebugSol();
  debug_feas = false;
  if (debug_sol) {
    if (relaxation_->isDebugSolFeas(0.000001, 0.000001)) {
      logger_->msgStream(LogDebug1) << me_ << "debug solution is feasible in"
       << " node " << node->getId() << " parent node " << parid << std::endl;
      debug_feas = true;
    } else {
      logger_->msgStream(LogDebug1) << me_ << "debug solution is not feasible "
        " in node " << node->getId() << " parent node " << parid << std::endl;
    }
  } 

  // presolve
  should_prune = presolveNode_(node, s_pool);
  if(should_prune) {
    node->removeWarmStart();
    if (debug_feas) {
      logger_->msgStream(LogDebug1) << me_ << "Presolve thinks node should be "
        << "pruned even though debug solution was feasible initially"
        << std::endl;
    }
    return;
  }

  // loop for cutting and resolving.
  while(true) {
    ++iter;
    should_resolve = false;

    if(ws_) {
      ws_->decrUseCnt();
      if(0 == ws_->getUseCnt()) {
        delete ws_;
      }
      ws_ = 0;
    }

#if SPEW
    logger_->msgStream(LogDebug) << me_ << "iteration " << iter <<
      ". Time = " << env_->getTime() << std::endl;
#endif
    engine_->setDualObjLimit(s_pool->getBestSolutionValue());

    solveRelaxation_();
    sol = engine_->getSolution();

    // check if the relaxation is infeasible or if the cost is too high.
    // In either case we can prune. Also set lb of node.
    should_prune = shouldPrune_(node, sol->getObjValue(), s_pool);
    if(should_prune) {
      if (debug_feas) {
        logger_->msgStream(LogDebug) << me_
          << "node is pruned even though debug solution was feasible initially"
          << std::endl;
      }
      break;
    }

    // update pseudo-cost from last branching.
    if(iter == 1) {
      brancher_->updateAfterSolve(node, sol);
    }

    // check feasibility. if it is feasible, we can still prune this node.
    isFeasible_(node, sol, s_pool, should_prune);
    if(should_prune) {
      if (debug_feas) {
        logger_->msgStream(LogDebug) << me_ << " node is pruned with a feasible"
          << " solution" << std::endl;
      }
      break;
    }

    if(iter == 1 && !node->getParent()) {
      // in root, in first iteration, run a heuristic. XXX: better management.
      for(HeurVector::iterator it = heurs_.begin(); it != heurs_.end(); ++it) {
        (*it)->solveNode(sol, node, rel, s_pool);
      }
      tightenBounds_(node, s_pool, sol, &sep_status);
    }

    // the node can not be pruned because of infeasibility or high cost.
    // continue processing.
    if(!(!node->getParent() && iter == 1 && sep_status == SepaResolve)) {
      // Do not do separate if we are in root and it is first iteration
      // and we have resolved it by tightenBounds_()
      if (debug_feas) {
        if (false==relaxation_->isDebugSolFeas(0.000001, 0.000001)) {
          logger_->msgStream(LogDebug) << me_ << "debug solution is cut before separate_\n";
        }
      }
      separate_(sol, node, s_pool, &sep_status);
      if (debug_feas) {
        if (false==relaxation_->isDebugSolFeas(0.000001, 0.000001)) {
          logger_->msgStream(LogDebug) << me_ << "separation routine has cut "
            << "out the debug solution that was feasible at the start of node"
            << std::endl;
        }
      }
    }

    if(sep_status == SepaPrune) {
      node->setStatus(NodeInfeasible);
      should_resolve = false;
      stats_.inf++;
      break;
    } else if(sep_status == SepaResolve) {
      should_resolve = true;
    } else {
      // save warm start information before branching. This step is expensive.
      ws_ = engine_->getWarmStartCopy();
      if(ws_) {
        ws_->incrUseCnt();
      }
      branches_ = brancher_->findBranches(relaxation_, node, sol, s_pool,
                                          br_status, mods);
      if(br_status == PrunedByBrancher) {
        should_prune = true;
        node->setStatus(NodeInfeasible);
        stats_.inf++;
        for(ModificationConstIterator miter = mods.begin(); miter != mods.end();
            ++miter) {
          delete *miter;
        }
        mods.clear();
        if (debug_feas) {
          logger_->msgStream(LogDebug1) << me_ <<  "node pruned by brancher "
            << "even though debug solution was feasible initially"
            << std::endl;
        }
        break;
      } else if(br_status == ModifiedByBrancher) {
        for(ModificationConstIterator miter = mods.begin(); miter != mods.end();
            ++miter) {
          node->addRMod(*miter);
          (*miter)->applyToProblem(relaxation_);
        }
        mods.clear();
        should_prune = presolveNode_(node, s_pool);
        if(should_prune) {
          if (debug_feas) {
            logger_->msgStream(LogDebug1) << me_ <<  "node pruned by presolve "
            << "even though debug solution was feasible initially"
            << std::endl;
          }
          break;
        }
        should_resolve = true;
      } else if(br_status == NoCandToBranch) {
        logger_->msgStream(LogDebug2) << me_ << "No candidates to branch. "
            << "Calling the original NLP to resolve the node" << std::endl;
        sol_found = false;
        error = fixNodeErr_(sol, s_pool, sol_found);
        ++stats_.tol_err;

        if(error == 0 && sol_found) {
          ++numSolutions_;
          node->setStatus(NodeOptimal);
          ++stats_.opt;
          should_prune = true;
        } else if(error == 1) {
          // NLP solved, feasible, but no better than the incumbent
          logger_->msgStream(LogDebug) << me_ << "NLP value not better than "
              << "incumbent. Pruning node " << node->getId() << std::endl;
          node->setStatus(NodeHitUb);
          ++stats_.ub;
          should_prune = true;
        } else {
          // NLP failed or unavailable: keep the old behaviour
          logger_->msgStream(LogInfo) << me_ << "NLP could not resolve node "
              << node->getId() << ". Accepting LP point as MINLP solution."
              << std::endl;
          s_pool->addSolution(sol);
          ++numSolutions_;
          node->setStatus(NodeOptimal);
          ++stats_.opt;
          should_prune = true;
        }
      } else if(cutMan_) {
        cutMan_->nodeIsBranched(node, sol, branches_->size());
      }
    }

    if(should_resolve == false) {
      break;
    }
  }

  if(cutMan_) {
    cutMan_->updatePool(relaxation_, sol);
    cutMan_->updateRel(sol, relaxation_);
  }
  if(!node->getParent()) {
    removeCuts_(sol);
  }
  node->removeWarmStart();
  return;
}

void PCBProcessor::removeCuts_(ConstSolutionPtr sol)
{
  HandlerIterator h;
  for(h = handlers_.begin(); h != handlers_.end(); ++h) {
    (*h)->removeCuts(relaxation_, sol);
  }
}

int PCBProcessor::fixNodeErr_(ConstSolutionPtr sol, SolutionPoolPtr s_pool,
                              bool& sol_found)
{
  sol_found = false;
  if(!nlpe_ || !orig_) {
    logger_->msgStream(LogInfo) << me_ << "fixNodeErr_: no NLP engine or orig_"
                            << std::endl;
    return -1;
  }

  const double* lpx = sol->getPrimal();
  const UInt n = orig_->getNumVars();
  DoubleVector varlb, varub;
  VariablePtr v, rv;
  double xv;

  // 1. fix integers at rounded LP values, continuous within node bounds
  for(VariableConstIterator vit = orig_->varsBegin(); vit != orig_->varsEnd();
      ++vit) {
    v = *vit;
    varlb.push_back(v->getLb());
    varub.push_back(v->getUb());
    if(v->getType() == Binary || v->getType() == Integer) {
      xv = floor(lpx[v->getIndex()] + 0.5);
      orig_->changeBound(v, xv, xv);
    } else {
      rv = relaxation_->getVariable(v->getIndex());
      orig_->changeBound(v, rv->getLb(), rv->getUb());
    }
  }

  // 2. solve the original NLP from the LP point
  orig_->setInitialPoint(lpx);
  EngineStatus status = nlpe_->solve();

  // 3. copy the result out, then restore bounds
  bool solved = false;
  double nlpval = INFINITY;
  DoubleVector nlpx;
  if(status == ProvenOptimal || status == ProvenLocalOptimal ||
     status == EngineIterationLimit) {
    nlpval = nlpe_->getSolutionValue();
    const double* nx = nlpe_->getSolution()->getPrimal();
    nlpx.assign(nx, nx + n);
    solved = true;
  } else {
    logger_->msgStream(LogInfo) << me_ << "fixNodeErr_: NLP status = "
                            << nlpe_->getStatusString() << std::endl;  
  }
  VariableConstIterator vit2 = orig_->varsBegin();
  for(UInt i = 0; i < n; ++i, ++vit2) {
    orig_->changeBound(*vit2, varlb[i], varub[i]);
  }
  if(!solved) {
    return -1;
  }

  // 4. check against the original problem
  double inf_meas = 0.0;
  if(!orig_->isFeasible(&nlpx[0], nlpval, inf_meas)) {
logger_->msgStream(LogInfo) << me_ << "fixNodeErr_: NLP point infeasible in "
    << "orig, inf = " << inf_meas << " nlpval = " << nlpval
    << " LP obj = " << sol->getObjValue() << std::endl;

    return -1;
  }

  // 5. improvement test (pool problem is the transformed one)
  double best = s_pool->getBestSolutionValue();
  bool improves = (best == INFINITY) ||
      (nlpval < best - oATol_ && nlpval < best - fabs(best) * oRTol_);
  if(!improves) {
    return 1;
  }

  // 6. pool needs a full-length array: LP values for aux variables,
  //    NLP values for the original variables (they come first)
  DoubleVector full(lpx, lpx + relaxation_->getNumVars());
  std::copy(nlpx.begin(), nlpx.end(), full.begin());
  s_pool->addSolution(&full[0], nlpval);
  sol_found = true;
  return 0;
}

void PCBProcessor::separate_(ConstSolutionPtr sol, NodePtr node,
                             SolutionPoolPtr s_pool, SeparationStatus* status)
{
  ModVector mods;
  HandlerIterator h;
  SeparationStatus st = SepaContinue;
  bool sol_found;
  ModVector p_mods; // Mods that are applied to the problem
  ModVector r_mods; // Mods that are applied to the relaxation.

  *status = SepaContinue;
  sol_found = false;
  for(h = handlers_.begin(); h != handlers_.end(); ++h) {
    (*h)->separate(sol, node, relaxation_, cutMan_, s_pool, p_mods, r_mods,
                   &sol_found, &st);
    if(st == SepaPrune) {
      *status = SepaPrune;
      break;
    } else if(st == SepaResolve) {
      *status = SepaResolve;
    }
    for(ModificationConstIterator m_iter = p_mods.begin();
        m_iter != p_mods.end(); ++m_iter) {
      node->addPMod(*m_iter);
    }
    for(ModificationConstIterator m_iter = r_mods.begin();
        m_iter != r_mods.end(); ++m_iter) {
      node->addRMod(*m_iter);
    }
    p_mods.clear();
    r_mods.clear();
  }
  if(true == sol_found) {
    ++numSolutions_;
  }
}

void PCBProcessor::setCutManager(CutManager* cutman)
{
  cutMan_ = cutman;
}

void PCBProcessor::setNLPEngine(EnginePtr e)
{
  nlpe_ = e;
  if(nlpe_ && orig_) {
    nlpe_->load(orig_);
  }
}

bool PCBProcessor::shouldPrune_(NodePtr node, double solval,
                                SolutionPoolPtr s_pool)
{
  bool should_prune = false;
  double best_cutoff;
#if SPEW
  logger_->msgStream(LogDebug1)
      << me_ << "in shouldPrune_(), solution value = " << solval 
             << " engine status = " << engine_->getStatusString() 
             << " time = " << env_->getTime()
             << std::endl;
#endif
  switch(engineStatus_) {
  case(FailedInfeas):
    node->setStatus(NodeInfeasible);
    should_prune = true;
    ++stats_.inf;
    ++stats_.prob;
    break;

  case(ProvenFailedCQInfeas):
    ++stats_.prob;
    //fall through

  case(ProvenInfeasible):
  case(ProvenLocalInfeasible):
    node->setStatus(NodeInfeasible);
    should_prune = true;
    ++stats_.inf;
    break;

  case(ProvenObjectiveCutOff):
    node->setStatus(NodeHitUb);
    should_prune = true;
    ++stats_.ub;
    break;

  case(ProvenUnbounded):
    should_prune = false;
    break;

  case(FailedFeas):
    if(node->getParent()) {
      node->setLb(node->getParent()->getLb());
    } else {
      node->setLb(-INFINITY);
    }
    node->setStatus(NodeContinue);
    ++stats_.prob;
    break;
    
  case(ProvenFailedCQFeas):
    if(node->getParent()) {
      node->setLb(node->getParent()->getLb());
    } else {
      node->setLb(-INFINITY);
    }
    node->setStatus(NodeContinue);
    ++stats_.prob;
    break;
    
  case(EngineIterationLimit):
    ++stats_.prob;
    // continue with this node by following ProvenLocalOptimal case.
    // fall through

  case(ProvenLocalOptimal):
  case(ProvenOptimal):
    node->setLb(solval);
    if(node->getParent() && node->getParent()->getLb() > solval + oATol_ &&
       node->getParent()->getLb() > solval + fabs(solval) * oRTol_) {
      logger_->msgStream(LogError) << me_ << "node lb lower than parent's lb. "
                                   << "Relaxation may not be convex or "
                                   << "engine has an issue." << std::endl;
    }
    best_cutoff = s_pool->getBestSolutionValue();
    if(solval >= best_cutoff - oATol_ ||
       solval >= best_cutoff - fabs(best_cutoff) * oRTol_ ||
       solval >= cutOff_) {
      node->setStatus(NodeHitUb);
      should_prune = true;
      ++stats_.ub;
    } else {
      should_prune = false;
      node->setStatus(NodeContinue);
    }
    break;
    
  case(EngineError):
    if(contOnErr_) {
      logger_->msgStream(LogError)
          << me_ << "engine reports error, "
          << " continuing in node " << node->getId() << std::endl;
      node->setStatus(NodeContinue);
      if(node->getParent()) {
        node->setLb(node->getParent()->getLb());
      } else {
        node->setLb(-INFINITY);
      }
    } else {
      logger_->msgStream(LogError)
          << me_ << "engine reports error, "
          << "pruning node " << node->getId() << std::endl;
      should_prune = true;
      node->setStatus(NodeInfeasible);
      ++stats_.inf;
    }
    ++stats_.prob;
    break;
  default:
    break;
  }

  return should_prune;
}

void PCBProcessor::solveRelaxation_()
{
#if SPEW
  logger_->msgStream(LogDebug1) << me_ << "solving relaxation. Time = "
    << env_->getTime() << std::endl;
#endif
  engineStatus_ = EngineError;
  engine_->solve();
  engineStatus_ = engine_->getStatus();
}

void PCBProcessor::tightenBounds_(NodePtr node, SolutionPoolPtr s_pool,
                                  ConstSolutionPtr sol,
                                  SeparationStatus* status)
{
  ModVector p_mods; // Mods that are applied to the problem
  ModVector r_mods; // Mods that are applied to the relaxation.
  bool is_feas;

#if SPEW
  logger_->msgStream(LogDebug1) << me_ << " tightening bounds. Time = " 
    << env_->getTime() << std::endl;
#endif

  for(HandlerIterator h = handlers_.begin(); h != handlers_.end(); ++h) {
    is_feas = (*h)->postSolveRootNode(relaxation_, s_pool, sol, p_mods, r_mods);
    for(ModificationConstIterator m_iter = p_mods.begin();
        m_iter != p_mods.end(); ++m_iter) {
      node->addPMod(*m_iter);
    }
    for(ModificationConstIterator m_iter = r_mods.begin();
        m_iter != r_mods.end(); ++m_iter) {
      node->addRMod(*m_iter);
    }
    p_mods.clear();
    r_mods.clear();

    if(!(is_feas)) {
      *status = SepaResolve;
    }
  }
}

void PCBProcessor::writeStats(std::ostream& out) const
{
  out << me_ << "nodes processed                       = " << stats_.proc
      << std::endl
      << me_ << "nodes branched                        = " << stats_.bra
      << std::endl
      << me_ << "nodes infeasible                      = " << stats_.inf
      << std::endl
      << me_ << "nodes optimal                         = " << stats_.opt
      << std::endl
      << me_ << "nodes hit ub                          = " << stats_.ub
      << std::endl
      << me_ << "nodes with problems                   = " << stats_.prob
      << std::endl
      << me_ << "nodes for which fixNodeErr was called = " << stats_.tol_err
      << std::endl;
}

void PCBProcessor::writeStats() const
{
  writeStats(logger_->msgStream(LogNone));
}

#if 0
void PCBProcessor::reset(NodePtr node)
{
  NodePtr t_node = node;

  while (t_node) {
    t_node->undoMods(relaxation_);
    t_node->undoMods(engine_);
    t_node = t_node->getParent();
  }
}
#endif

