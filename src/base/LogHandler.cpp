//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file LogHandler.cpp
 * \brief Implement the handler for functions of type
 * y=log(x).
 * \author Neeraj Kumar, IIT Bombay
 */


#include <cassert>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <map>
#include "LinConMod.h"
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Constraint.h"
#include "Environment.h"
#include "LogHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "Logger.h"
#include "Node.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Timer.h"
#include "Variable.h"


using namespace Minotaur;

const std::string LogHandler::me_ = "LogHandler: ";
LogHandler::LogHandler(EnvPtr env, ProblemPtr problem)
  : pStats_(),
    sStats_(),
    bTol_(1e-4),
    // env_(env),
    // orig_(problem),
    // optCuts_(),
    aTol_(1e-6),
    //rTol_(1e-6),
    fTol_(1e-5),
    p_(problem),
    log_(env->getLogger()),
    timer_(env->getTimer()),
    relTime_(0.0)
    // tmpX_(),
    // grad_()
{
  setModFlags(true, true);
  // tmpX_.assign(problem->getNumVars(), 0.0);
  // grad_.assign(problem->getNumVars(), 0.0);
}

LogHandler::~LogHandler()
{
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

void LogHandler::relaxInitInc(RelaxationPtr rel,
                              SolutionPool *,
                              bool *is_inf)
{
  double stime = timer_->query();
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    LogCons &cd = **it;
    cd.riv = rel->getVariable(cd.iv->getIndex());
    cd.rov = rel->getVariable(cd.ov->getIndex());
    cd.secCon = 0;
    if (cd.riv->getUb() <= 0.0) {
      *is_inf = true;
      return;
    }
    addSecant_(cd, rel);
    addLin_(cd, rel);
  }
  *is_inf = false;
  relTime_ += timer_->query() - stime;
}

void LogHandler::relaxNodeInc(NodePtr node,
                              RelaxationPtr rel,
                              bool *is_infeasible)
{
  double stime = timer_->query();
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "Updating log relaxation for node "
                             << node->getId() << std::endl;
#endif

  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if ((*it)->riv->getUb() <= 0.0) {
      *is_infeasible = true;
      return;
    }
    if (modRel_) {
      ModificationPtr mod = addSecant_(**it, rel);
      if (mod) {
        node->addRMod(mod);
      }
    }
  }

  *is_infeasible = false;
  relTime_ += timer_->query() - stime;
}

double LogHandler::getViol_(const LogCons &cd, const DoubleVector &x) const
{
  double xval = x[cd.riv->getIndex()];
  double fhat = x[cd.rov->getIndex()];
  if (!(xval > 0.0) || !std::isfinite(xval) || !std::isfinite(fhat)) {
    return 1e9;
  }

  double fval = std::log(xval);
  double absViol = std::fabs(fhat - fval);
  double relViol = absViol;

  if (std::fabs(fval) + absViol > 1.0) {
    relViol = absViol / (std::fabs(fval) + absViol);
  }
  return relViol;
}

ConstraintPtr LogHandler::addTangent_(VariablePtr x, VariablePtr y, double x0,
                                      RelaxationPtr rel)
{
  if (!(x0 > 0.0) || !std::isfinite(x0)) {
    return 0;
  }
  // Scale large-x tangents so LinearFunction retains their x coefficient.
  const double scale = x0 > 1e8 ? x0 / 1024.0 : 1.0;
  if (!std::isfinite(scale / x0)) {
    return 0;
  }
  LinearFunctionPtr lf = new LinearFunction();
  lf->addTerm(y, scale);
  lf->addTerm(x, -scale / x0);
  FunctionPtr f = (FunctionPtr) new Function(lf);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "tangent for " << y->getName()
                             << " = log(" << x->getName() << ") at " << x0
                             << std::endl;
#endif
  return rel->newConstraint(f, -INFINITY, scale * (std::log(x0) - 1.0));
}

void LogHandler::addLin_(LogCons &cd, RelaxationPtr rel)
{
  double a = cd.riv->getLb();
  double b = cd.riv->getUb();
  addTangent_(cd.riv, cd.rov, a, rel);
  if (b != a) {
    addTangent_(cd.riv, cd.rov, b, rel);
    double point = 1.0;
    if (a > 0.0 && std::isfinite(b)) {
      const double width = b - a;
      const double xi = (a / width) * (std::log(b) - std::log(a)) * b;
      point = std::min(std::max(xi, a + 0.05 * width), b - 0.05 * width);
    }
    addTangent_(cd.riv, cd.rov, point, rel);
  }
}

void LogHandler::addCut_(VariablePtr x, VariablePtr y, double xval,
                         double yval, RelaxationPtr rel, bool &ifcuts)
{
  ifcuts = (yval - std::log(xval) > aTol_);
  if (ifcuts) {
    ifcuts = (addTangent_(x, y, xval, rel) != 0);
#if SPEW
    log_->msgStream(LogDebug1) << me_ << "Separation cut added for violation "
                               << yval - std::log(xval) << " (Threshold was "
                               << aTol_ << ")" << std::endl;
#endif
  }
}


ModificationPtr LogHandler::addSecant_(LogCons &cd, RelaxationPtr rel)
{
  const double l = cd.riv->getLb();
  const double u = cd.riv->getUb();
  double rhs = l > 0.0 ? std::log(l) : -INFINITY;
  LinearFunctionPtr lf = new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  if (l > 0.0 && u > l && std::isfinite(u)) {
    const double slope = (std::log(u) - rhs) / (u - l);
    if (std::isfinite(slope)) {
      lf->addTerm(cd.riv, -slope);
      rhs += lf->getWeight(cd.riv) * l;
    }
  }
  if (!cd.secCon) {
    cd.secCon = rel->newConstraint(new Function(lf), rhs, INFINITY);
    return 0;
  }
  // Compare with the live row: backtracking can restore an earlier secant.
  if (rhs == cd.secCon->getLb() &&
      lf->getWeight(cd.riv) == cd.secCon->getLinearFunction()->getWeight(cd.riv)) {
    delete lf;
    return 0;
  }
  ModificationPtr mod = new LinConMod(cd.secCon, lf, rhs, INFINITY);
  mod->applyToProblem(rel);
  return mod;
}

void LogHandler::addConstraint(ConstraintPtr newcon,
                               ConstVariablePtr ivar,
                               ConstVariablePtr ovar,
                               char sense)
{
  assert(sense == 'E');   // transformed problem has only equalities
  Handler::addConstraint(newcon);
  consd_.push_back(new LogCons(newcon, ivar, ovar, sense));
}


bool LogHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr rel,
                            bool &isfeas, double &inf_meas)
{
  return isFeasible_(sol, rel, isfeas, inf_meas);
}


bool LogHandler::isFeasible_(ConstSolutionPtr sol, RelaxationPtr rel, bool &should_prune,
                             double &inf_meas)
{
  const double *primal = sol->getPrimal();
  DoubleVector x(primal, primal + rel->getNumVars());
  should_prune = false;
  bool isfeas = true;
  inf_meas = 0.0;

  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double viol = getViol_(**it, x);
    if (viol > fTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Log constraint violated: ";
      (*it)->con->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}

void LogHandler::separate(ConstSolutionPtr sol, NodePtr, RelaxationPtr rel,
                          CutManager *, SolutionPoolPtr, ModVector &,
                          ModVector &, bool *sol_found, SeparationStatus *status)
{
  double xval, yval;
  double stime = timer_->query();
  const double *x = sol->getPrimal();
  ++sStats_.iters;
  *sol_found = false;
  *status = SepaContinue;
  
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    LogCons *cd = *it;
    xval = x[cd->riv->getIndex()];
    yval = x[cd->rov->getIndex()];
    bool added = false;

    if (!(xval > 0.0)) {
      continue;
    }
    addCut_(cd->riv, cd->rov, xval, yval, rel, added);
    if (added) {
      *status = SepaResolve;
      ++sStats_.tangentcuts;
    }
  }
  sStats_.time += timer_->query() - stime;
}

void LogHandler::getBranchingCandidates(RelaxationPtr,
                                        const DoubleVector &x,
                                        ModVector &,
                                        BrVarCandSet &cands,
                                        BrCandVector &,
                                        bool &is_inf)
{
  std::map<ConstVariablePtr, double> allCands;
  std::map<ConstVariablePtr, double>::iterator curc_it;

  is_inf = false;
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    LogCons &cd = **it;
    double curviol = getViol_(cd, x);
    if (curviol > fTol_) {
#if SPEW
      log_->msgStream(LogDebug1)
          << "branching candidate for ln(x): " << cd.iv->getName()
          << " value = " << x[cd.riv->getIndex()]
          << " aux var: " << cd.ov->getName()
          << " value = " << x[cd.rov->getIndex()]
          << " violation = " << curviol << std::endl;
#endif
      ConstVariablePtr v = cd.riv;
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

// LP value pushed 10% inside the bounds 
double LogHandler::getBrPoint_(VariablePtr v, double xval) const
{
  double minFromBds = 0.1;
  double lb  = v->getLb();
  double ub  = v->getUb();
  if (!std::isfinite(lb)) {
    lb = std::min(0.0, xval - std::max(1.0, std::fabs(xval)));
  }
  if (!std::isfinite(ub)) {
    ub = std::max(1.0, xval + std::max(1.0, std::fabs(xval)));
  }
  double len = ub - lb;
  double value = xval;

  if (value < lb + minFromBds * len) {
    value = lb + minFromBds * len;
  } else if (value > ub - minFromBds * len) {
    value = ub - minFromBds * len;
  }
  if (!(value > v->getLb() + 1e-8 && value < v->getUb() - 1e-8)) {
    log_->msgStream(LogDebug1) <<me_<< "Warning!  Branching on variable with bounds/value: ["
              << v->getLb() << " , " << value << "  " << v->getUb() << " ]"
              << std::endl;
  }
  return value;
}

ModificationPtr LogHandler::getBrMod(BrCandPtr cand,
                                     DoubleVector &x,
                                     RelaxationPtr,
                                     BranchDirection brdir)
{
  LinModsPtr lmods = (LinModsPtr) new LinMods();
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();
  double value = getBrPoint_(v, x[v->getIndex()]);

  VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(
      v, (brdir == DownBranch) ? Upper : Lower, value);
  lmods->insert(bmod);
  return lmods;
}

Branches LogHandler::getBranches(BrCandPtr cand,
                                 DoubleVector &x,
                                 RelaxationPtr rel,
                                 SolutionPoolPtr)
{
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();   // relaxation variable
  VariablePtr v2 = 0;                // original variable
  double value = getBrPoint_(v, x[v->getIndex()]);
  VarBoundModPtr mod;
  Branches branches = (Branches) new BranchPtrVector();

  // Down branch
  BranchPtr branch = (BranchPtr) new Branch();
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = (VarBoundModPtr) new VarBoundMod(v2, Upper, value);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    branch->addRMod(mod);
  }
  branch->setActivity(value);
  branches->push_back(branch);

  // Up branch
  branch = (BranchPtr) new Branch();
  if (modProb_) {
    mod = (VarBoundModPtr) new VarBoundMod(v2, Lower, value);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    branch->addRMod(mod);
  }
  branch->setActivity(value);
  branches->push_back(branch);

  vcand->setNumBranches(2);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "branching on " << v->getName()
                             << " <= " << value << " or >= " << value
                             << std::endl;
#endif
  return branches;
}

namespace {
bool integerVar(ConstVariablePtr v)
{
  return v->getType() == Binary || v->getType() == ImplBin ||
         v->getType() == Integer || v->getType() == ImplInt;
}

double logLower(double x)
{
  return x > 0.0 ? std::nextafter(std::log(x), -INFINITY) : -INFINITY;
}

double logUpper(double x)
{
  return std::nextafter(std::log(x), INFINITY);
}

double expLower(double y, ConstVariablePtr x)
{
  double l = std::nextafter(std::exp(y), -INFINITY);
  return std::max(integerVar(x) ? 1.0 : 0.0, l);
}

double expUpper(double y)
{
  return std::nextafter(std::exp(y), INFINITY);
}
}

bool LogHandler::propLogBnds_(LogConsPtr cd, bool *changed)
{
  VariablePtr x = const_cast<VariablePtr>(cd->iv);
  VariablePtr y = const_cast<VariablePtr>(cd->ov);
  if (x->getUb() <= 0.0 ||
      updatePBnds_(y, logLower(x->getLb()), logUpper(x->getUb()), changed) < 0) {
    return true;
  }
  return updatePBnds_(x, expLower(y->getLb(), x), expUpper(y->getUb()),
                      changed) < 0;
}

void LogHandler::snapIntBnds_(ConstVariablePtr p, double &newlb,
                              double &newub) const
{
  if (integerVar(p)) {
    if (std::isfinite(newlb)) {
      const double near = std::round(newlb);
      newlb = std::fabs(newlb - near) < bTol_ ? near : std::ceil(newlb);
    }
    if (std::isfinite(newub)) {
      const double near = std::round(newub);
      newub = std::fabs(newub - near) < bTol_ ? near : std::floor(newub);
    }
  }
}

int LogHandler::updatePBnds_(VariablePtr p, double lb, double ub, bool *changed)
{
  snapIntBnds_(p, lb, ub);
  lb = std::max(lb, p->getLb());
  ub = std::min(ub, p->getUb());
  if (lb > ub) {
    return lb - ub > bTol_ ? -1 : 0;
  }
  if (lb > p->getLb() || ub < p->getUb()) {
    p->setLb_(lb);
    p->setUb_(ub);
    *changed = true;
    ++pStats_.vBnd;
  }
  return 0;
}

bool LogHandler::varBndsFromCons_(bool *changed)
{
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (propLogBnds_(*it, changed)) {
      return true;
    }
  }
  return false;
}
 
SolveStatus LogHandler::presolve(PreModQ *, bool *changed, Solution **)
{
  double stime = timer_->query();
  ++pStats_.iters;
  *changed = false;
  bool inf = varBndsFromCons_(changed);
  pStats_.time += timer_->query() - stime;
  return inf ? SolvedInfeasible : Finished;
}

bool LogHandler::presolveNode(RelaxationPtr rel,
                              NodePtr,
                              SolutionPoolPtr,
                              ModVector &p_mods,
                              ModVector &r_mods)
{
  double stime = timer_->query();
  bool inf = false;

  bool changed;
  do {
    changed = false;
    for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
      if (propLogNodeBnds_(**it, rel, p_mods, r_mods, &changed)) {
        inf = true;
        break;
      }
    }
  } while (changed && !inf);

  if (!inf && modRel_) {
    for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
      ModificationPtr mod = addSecant_(**it, rel);
      if (mod) {
        r_mods.push_back(mod);
      }
    }
  }
  pStats_.nodeTime += timer_->query() - stime;
  return inf;                       // true => prune node
}

bool LogHandler::propLogNodeBnds_(LogCons &cd, RelaxationPtr rel,
                                  ModVector &p_mods, ModVector &r_mods,
                                  bool *changed)
{
  VariablePtr x = cd.riv;
  VariablePtr y = cd.rov;
  double xl = x->getLb(), xu = x->getUb();
  if (modProb_) {
    xl = std::max(xl, cd.iv->getLb());
    xu = std::min(xu, cd.iv->getUb());
  }
  if (xu <= 0.0 || tightenNode_(y, logLower(xl), logUpper(xu), rel,
                                p_mods, r_mods, changed) < 0) {
    return true;
  }
  double yl = y->getLb(), yu = y->getUb();
  if (modProb_) {
    yl = std::max(yl, cd.ov->getLb());
    yu = std::min(yu, cd.ov->getUb());
  }
  return tightenNode_(x, expLower(yl, x), expUpper(yu), rel,
                      p_mods, r_mods, changed) < 0;
}

int LogHandler::tightenNode_(VariablePtr rv, double lb, double ub,
                             RelaxationPtr rel, ModVector &p_mods,
                             ModVector &r_mods, bool *changed)
{
  VariablePtr pv = modProb_ ? rel->getOriginalVar(rv) : 0;
  snapIntBnds_(pv ? pv : rv, lb, ub);
  lb = std::max(lb, rv->getLb());
  ub = std::min(ub, rv->getUb());
  if (pv) {
    lb = std::max(lb, pv->getLb());
    ub = std::min(ub, pv->getUb());
  }
  if (lb > ub) {
    return lb - ub > bTol_ ? -1 : 0;
  }
  if (pv) {
    applyBnds_(pv, p_, lb, ub, p_mods, changed);
  }
  if (modRel_) {
    applyBnds_(rv, rel, lb, ub, r_mods, changed);
  }
  return 0;
}

void LogHandler::applyBnds_(VariablePtr v, ProblemPtr problem, double lb,
                            double ub, ModVector &mods, bool *changed)
{
  if (lb > v->getLb()) {
    VarBoundModPtr m = new VarBoundMod(v, Lower, lb);
    m->applyToProblem(problem);
    mods.push_back(m);
    *changed = true;
    ++pStats_.nodeBnd;
  }
  if (ub < v->getUb()) {
    VarBoundModPtr m = new VarBoundMod(v, Upper, ub);
    m->applyToProblem(problem);
    mods.push_back(m);
    *changed = true;
    ++pStats_.nodeBnd;
  }
}

std::string LogHandler::getName() const
{
  return "LogHandler (Handling log terms).";
}

void LogHandler::writeStats(std::ostream &out) const
{
  std::streamsize p = out.precision(6); 
  out << me_ << "Statistics for presolve by LogHandler:" << std::endl
      << me_ << "Number of iterations            = " << pStats_.iters << std::endl
      << me_ << "Number of log constraints       = " << consd_.size() << std::endl
      << me_ << "Times variables tightened       = " << pStats_.vBnd << std::endl
      << me_ << "Time taken in presolve          = " << pStats_.time << std::endl
      << me_ << "Node bounds tightened          = " << pStats_.nodeBnd << std::endl
      << me_ << "Time taken in node presolve    = " << pStats_.nodeTime << std::endl;
 
  out << me_ << "Statistics for relaxation by LogHandler:" << std::endl
      << me_ << "Time taken in relaxation        = " << relTime_ << std::endl;
  
  out << me_ << "Statistics for separation by LogHandler:" << std::endl
      << me_ << "Number of calls to separate     = " << sStats_.iters << std::endl
      << me_ << "Number of tangent cuts added    = " << sStats_.tangentcuts << std::endl
      << me_ << "Time taken in separation        = " << sStats_.time << std::endl;
  out.precision(p);
}
 
