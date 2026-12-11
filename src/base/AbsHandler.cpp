//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file AbsHandler.cpp
 * \brief Implement the handler for functions of type y = |x|.
 * \author Neeraj Kumar, IIT Bombay
 */

#include <cassert>
#include <cmath>
#include <iostream>
#include <algorithm>
#include <map>
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Environment.h"
#include "AbsHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "LinConMod.h"
#include "Constraint.h"
#include "Logger.h"
#include "Node.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Timer.h"
#include "Variable.h"

using namespace Minotaur;

const std::string AbsHandler::me_ = "AbsHandler: ";

AbsHandler::AbsHandler(EnvPtr env, ProblemPtr problem)
  : bStats_(),
    pStats_(),
    UBd_(1e15),
    eTol_(1e-5),
    p_(problem),
    log_(env->getLogger()),
    timer_(env->getTimer()),
    relTime_(0.0)
{
  setModFlags(true, true);
}

AbsHandler::~AbsHandler()
{
  for (AbsConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

void AbsHandler::addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                               ConstVariablePtr ovar, char sense)
{
  assert(sense == 'E');   // transformed problem has only equalities
  Handler::addConstraint(newcon);
  consd_.push_back(new AbsCons(newcon, ivar, ovar, sense));
}

void AbsHandler::addLin_(AbsCons &cd, RelaxationPtr rel)
{
  if (cd.riv == cd.rov) {
    // x = |x| reduces to x >= 0.
    LinearFunctionPtr lf = new LinearFunction();
    lf->addTerm(cd.riv, 1.0);
    rel->newConstraint(new Function(lf), 0.0, INFINITY);
    return;
  }
  for (int i = 0; i < 2; ++i) {
    LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
    lf->addTerm(cd.rov, 1.0);
    lf->addTerm(cd.riv, i == 0 ? -1.0 : 1.0);   // y - x >= 0, y + x >= 0
    rel->newConstraint((FunctionPtr) new Function(lf), 0.0, INFINITY);
  }
}

ModificationPtr AbsHandler::addSecant_(AbsCons &cd, RelaxationPtr rel)
{
  double rlb = cd.riv->getLb(), rub = cd.riv->getUb();

  if (cd.riv == cd.rov) return nullptr;

  double a = rlb, b = rub;
  double m = 0.0, lb = -INFINITY, ub = INFINITY;
  bool pos = (a >= 0.0), neg = (b <= 0.0);

  // y = |x| is convex: x >= 0: y <= x; x <= 0: y <= -x; else chord
  if (pos || neg) {
    m = pos ? 1.0 : -1.0;
    ub = 0.0;
  } else if (a > -UBd_ && b < UBd_) {   // y = ((a + b)x - 2ab)/(b - a)
    m = (a + b) / (b - a);
    // Set the intercept below after LinearFunction stores the slope.
  } else if (a > -UBd_) {               // unbounded above: slope 1 through (a,|a|)
    m = 1.0;
    ub = -2.0 * a;
  } else if (b < UBd_) {                // unbounded below: slope -1 through (b,b)
    m = -1.0;
    ub = 2.0 * b;
  }

  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  if (m != 0.0) {
    lf->addTerm(cd.riv, -m);
  }
  const double k = lf->getWeight(cd.riv);
  if (!pos && !neg && a > -UBd_ && b < UBd_) {
    // The stored slope can differ from -m when a tiny coefficient is dropped.
    ub = std::nextafter(std::max(std::fma(k, a, -a), std::fma(k, b, b)), INFINITY);
  }
  if (!cd.secCon) {
    cd.secCon = rel->newConstraint(new Function(lf), lb, ub);
    return nullptr;
  }
  if (cd.secCon->getUb() == ub && cd.secCon->getLinearFunction()->getWeight(cd.riv) == k) {
    delete lf;
    return nullptr;
  }
  LinConModPtr mod = new LinConMod(cd.secCon, lf, lb, ub);
  mod->applyToProblem(rel);
  return mod;
}

ModificationPtr AbsHandler::relaxAbs_(AbsCons &cd, RelaxationPtr rel, bool init)
{
  if (init) {
    cd.riv = rel->getVariable(cd.iv->getIndex());
    cd.rov = rel->getVariable(cd.ov->getIndex());
    cd.secCon = nullptr;
    if (cd.riv->getLb() <= -UBd_) ++bStats_.dlb;   // infinite
    if (cd.riv->getUb() >= UBd_) ++bStats_.dub;
  }
  ModificationPtr mod = addSecant_(cd, rel);
  if (init) {
    // if (cd.sense != 'G')   // not required: only equalities
    addLin_(cd, rel);         // y >= +-x: global, exact
  }
  return mod;
}

void AbsHandler::relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf)
{
  double stime = timer_->query();
  for (AbsConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    relaxAbs_(**it, rel, true);
  }
  *is_inf = false;
  relTime_ += timer_->query() - stime;
}

void AbsHandler::relaxNodeInc(NodePtr node, RelaxationPtr rel, bool *is_infeasible)
{
  double stime = timer_->query();
  for (AbsConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (modRel_) {
      ModificationPtr mod = relaxAbs_(**it, rel, false);
      if (mod) node->addRMod(mod);
    }
  }
  *is_infeasible = false;
  relTime_ += timer_->query() - stime;
}

double AbsHandler::getViol_(const AbsCons &cd, const DoubleVector &x) const
{
  // x on one side of 0: |x| is linear and the relaxation (y >= +-x, y <= +-x)
  // is exact, nothing to branch on
  if (cd.riv->getLb() >= 0.0 || cd.riv->getUb() <= 0.0) {
    return 0.0;
  }

  double fval = std::fabs(x[cd.riv->getIndex()]);
  double absViol = std::fabs(x[cd.rov->getIndex()] - fval);
  double relViol = absViol;

  if (fval + absViol > 1.0) {
    relViol = absViol / (fval + absViol);
  }
  return relViol;
}

bool AbsHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr, bool &,
                            double &inf_meas)
{
  const double *primal = sol->getPrimal();
  DoubleVector x(primal, primal + p_->getNumVars());
  bool isfeas = true;
  inf_meas = 0.0;

  for (AbsConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double viol = getViol_(**it, x);
    if (viol > eTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Abs constraint violated: ";
      (*it)->con->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}

// No cuts: the relaxation is exact once x is on one side of 0, and branching
// at 0 is the only way to get there.
void AbsHandler::separate(ConstSolutionPtr, NodePtr, RelaxationPtr,
                          CutManager *, SolutionPoolPtr, ModVector &,
                          ModVector &, bool *sol_found, SeparationStatus *)
{
  *sol_found = false;
}

void AbsHandler::getBranchingCandidates(RelaxationPtr, const DoubleVector &x,
                                        ModVector &, BrVarCandSet &cands,
                                        BrCandVector &, bool &is_inf)
{
  std::map<ConstVariablePtr, double> allCands;
  std::map<ConstVariablePtr, double>::iterator curc_it;

  is_inf = false;
  for (AbsConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double curviol = getViol_(**it, x);   // > 0 only if x straddles 0
    if (curviol > eTol_) {
      ConstVariablePtr v = (*it)->riv;
      curc_it = allCands.find(v);
      if (curc_it == allCands.end()) {
        allCands[v] = curviol;
      } else {
        curc_it->second += curviol;
      }
    }
  }

  for (curc_it = allCands.begin(); curc_it != allCands.end(); ++curc_it) {
    BrVarCandPtr br_can = (BrVarCandPtr) new BrVarCand(
        curc_it->first, curc_it->first->getIndex(), curc_it->second,
        curc_it->second);
    cands.insert(br_can);
  }
}

// Always branch exactly at x = 0: both children are one-sided, so the
// relaxation is exact there and x is never branched on again.
ModificationPtr AbsHandler::getBrMod(BrCandPtr cand, DoubleVector &,
                                     RelaxationPtr, BranchDirection brdir)
{
  LinModsPtr lmods = (LinModsPtr) new LinMods();
  VariablePtr v = dynamic_cast<BrVarCand *>(cand)->getVar();

  VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(
      v, (brdir == DownBranch) ? Upper : Lower, 0.0);
  lmods->insert(bmod);
  return lmods;
}

Branches AbsHandler::getBranches(BrCandPtr cand, DoubleVector &,
                                 RelaxationPtr rel, SolutionPoolPtr)
{
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();   // relaxation variable
  VariablePtr v2 = 0;                // original variable
  VarBoundModPtr mod;
  Branches branches = (Branches) new BranchPtrVector();

  // Down branch: x <= 0
  BranchPtr branch = (BranchPtr) new Branch();
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = (VarBoundModPtr) new VarBoundMod(v2, Upper, 0.0);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Upper, 0.0);
    branch->addRMod(mod);
  }
  branch->setActivity(0.0);
  branches->push_back(branch);

  // Up branch: x >= 0
  branch = (BranchPtr) new Branch();
  if (modProb_) {
    mod = (VarBoundModPtr) new VarBoundMod(v2, Lower, 0.0);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Lower, 0.0);
    branch->addRMod(mod);
  }
  branch->setActivity(0.0);
  branches->push_back(branch);

  vcand->setNumBranches(2);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "branching on " << v->getName()
                             << " <= 0 or >= 0" << std::endl;
#endif
  return branches;
}

AbsHandler::Interval AbsHandler::bounds_(VariablePtr v)
{
  return {v->getLb(), v->getUb()};
}

AbsHandler::Interval AbsHandler::intersect_(Interval a, Interval b)
{
  return {std::max(a.lb, b.lb), std::min(a.ub, b.ub)};
}

bool AbsHandler::integral_(VariablePtr v)
{
  const VariableType t = v->getType();
  return t == Integer || t == ImplInt || t == Binary || t == ImplBin;
}

void AbsHandler::applyBnds_(VariablePtr v, ProblemPtr p, Interval a,
                            ModVector &mods, bool *changed)
{
  if (a.lb > v->getLb()) {
    VarBoundModPtr m = new VarBoundMod(v, Lower, a.lb);
    m->applyToProblem(p);
    mods.push_back(m);
    *changed = true;
  }
  if (a.ub < v->getUb()) {
    VarBoundModPtr m = new VarBoundMod(v, Upper, a.ub);
    m->applyToProblem(p);
    mods.push_back(m);
    *changed = true;
  }
}

bool AbsHandler::propAbsBnds_(AbsConsPtr cd, bool *changed, RelaxationPtr rel,
                              ModVector *pm, ModVector *rm)
{
  VariablePtr x = cd->iv, y = cd->ov;
  VariablePtr rx = rel ? rel->getRelaxationVar(x) : x;
  VariablePtr ry = rel ? rel->getRelaxationVar(y) : y;
  Interval xb = bounds_(rx), yb = bounds_(ry);
  if (rel && modProb_) {
    xb = intersect_(xb, bounds_(x));
    yb = intersect_(yb, bounds_(y));
  }
  yb.lb = std::max(0.0, yb.lb);
  Interval nx = {INFINITY, -INFINITY}, ny = nx;
  const bool integerMagnitude = integral_(x) || integral_(y);
  for (int sign : {1, -1}) {
    if (x == y && sign < 0) continue;
    Interval magnitude = sign > 0 ? xb : Interval{-xb.ub, -xb.lb};
    magnitude = intersect_(magnitude, yb);
    if (integerMagnitude) {
      magnitude = intersect_(magnitude, {std::ceil(magnitude.lb - eTol_),
                                        std::floor(magnitude.ub + eTol_)});
    }
    if (magnitude.lb > magnitude.ub) continue;
    const Interval branch = sign > 0 ? magnitude : Interval{-magnitude.ub, -magnitude.lb};
    nx = {std::min(nx.lb, branch.lb), std::max(nx.ub, branch.ub)};
    ny = {std::min(ny.lb, magnitude.lb), std::max(ny.ub, magnitude.ub)};
  }
  if (nx.lb > nx.ub) return true;

  if (!rel) {
    VariablePtr vars[] = {x, y};
    const Interval ranges[] = {nx, ny};
    for (int i = 0; i < 2; ++i) {
      if (ranges[i].lb > vars[i]->getLb() || ranges[i].ub < vars[i]->getUb()) {
        vars[i]->setLb_(ranges[i].lb);
        vars[i]->setUb_(ranges[i].ub);
        ++pStats_.vBnd;
        *changed = true;
      }
    }
  } else {
    if (modProb_) {
      applyBnds_(x, p_, nx, *pm, changed);
      applyBnds_(y, p_, ny, *pm, changed);
    }
    if (modRel_) {
      applyBnds_(rx, rel, nx, *rm, changed);
      applyBnds_(ry, rel, ny, *rm, changed);
    }
  }
  return false;
}

bool AbsHandler::varBndsFromCons_(bool *changed)
{
  for (AbsConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (propAbsBnds_(*it, changed)) {
      return true;
    }
  }
  return false;
}

SolveStatus AbsHandler::presolve(PreModQ *, bool *changed, Solution **)
{
  double stime = timer_->query();
  ++pStats_.iters;
  *changed = false;
  bool inf = varBndsFromCons_(changed);
  pStats_.time += timer_->query() - stime;
  return inf ? SolvedInfeasible : Finished;
}

bool AbsHandler::presolveNode(RelaxationPtr rel, NodePtr, SolutionPoolPtr,
                              ModVector &p_mods, ModVector &r_mods)
{
  bool changed;
  do {
    changed = false;
    for (AbsConsPtr cd : consd_) {
      if (propAbsBnds_(cd, &changed, rel, &p_mods, &r_mods)) return true;
    }
  } while (changed);
  if (modRel_) {
    for (AbsConsPtr cd : consd_) {
      ModificationPtr mod = addSecant_(*cd, rel);
      if (mod) r_mods.push_back(mod);
    }
  }
  return false;
}

std::string AbsHandler::getName() const
{
  return "AbsHandler (Handling y=|x| terms).";
}

void AbsHandler::writeStats(std::ostream &out) const
{
  std::streamsize p = out.precision(6);

  out << me_ << "Statistics for presolve by AbsHandler:" << std::endl
      << me_ << "Number of iterations            = " << pStats_.iters << std::endl
      << me_ << "Number of abs constraints       = " << consd_.size() << std::endl
      << me_ << "Times variables tightened       = " << pStats_.vBnd << std::endl
      << me_ << "Time taken in presolve          = " << pStats_.time << std::endl;

  out << me_ << "Statistics for relaxation by AbsHandler:" << std::endl
      << me_ << "Time taken in relaxation        = " << relTime_ << std::endl
      << me_ << "Constraints with default lb     = " << bStats_.dlb << std::endl
      << me_ << "Constraints with default ub     = " << bStats_.dub << std::endl;
  out.precision(p);
  // not required: AbsHandler adds no cuts
  // out << me_ << "Statistics for separation by AbsHandler:" << std::endl
  //     << me_ << "Number of calls to separate     = " << sStats_.iters << std::endl
  //     << me_ << "Number of tangent cuts added    = " << sStats_.tangentcuts << std::endl
  //     << me_ << "Time taken in separation        = " << sStats_.time << std::endl;
}
