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
  : bStats_(),
    pStats_(),
    sStats_(),
    LBd_(1e-6),
    UBd_(1e50),
    bTol_(1e-4),
    // env_(env),
    // orig_(problem),
    // optCuts_(),
    aTol_(1e-6),
    //rTol_(1e-6),
    fTol_(1e-5),
    vTol_(1e-6),
    p_(problem),
    log_(env->getLogger()),
    timer_(env->getTimer()),
    relTime_(0.0)
    // tmpX_(),
    // grad_()
{
  // tmpX_.assign(problem->getNumVars(), 0.0);
  // grad_.assign(problem->getNumVars(), 0.0);
}

LogHandler::~LogHandler()
{
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

void LogHandler::relaxLog_(LogCons &cd, RelaxationPtr rel, bool init)
{
  if (init) {
    cd.riv = rel->getVariable(cd.iv->getIndex());
    cd.rov = rel->getVariable(cd.ov->getIndex());
    cd.lastLb = cd.lastUb = NAN;
   }

    // secant: created at the root (init), overwritten at every later node
  addSecant_(cd, rel);

  // tangents are added once at the root and then later using separation
  if (init) {
    addLin_(cd, rel);
  }
}

void LogHandler::relaxInitInc(RelaxationPtr rel,
                              SolutionPool *,
                              bool *is_inf)
{
  double stime = timer_->query();
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    relaxLog_(**it, rel, true);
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
    relaxLog_(**it, rel, false);
  }

  *is_infeasible = false;
  relTime_ += timer_->query() - stime;
}

double LogHandler::getViol_(const LogCons &cd, const DoubleVector &x) const
{
  double xval = x[cd.riv->getIndex()];
  double fhat = x[cd.rov->getIndex()];
  double xlb = cd.riv->getLb();
  double xub = cd.riv->getUb();
  // x (nearly) fixed inside the domain: relaxation is exact
  if (xlb > 0.0 && std::log(xub / xlb) < vTol_) {
    return 0.0;
  }
  // outside default domain
  if (xval < LBd_) {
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
  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(y, 1.0);
  lf->addTerm(x, -1.0 / x0);
  FunctionPtr f = (FunctionPtr) new Function(lf);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "tangent for " << y->getName()
                             << " = log(" << x->getName() << ") at " << x0
                             << std::endl;
#endif
  return rel->newConstraint(f, -INFINITY, std::log(x0) - 1.0);
}

void LogHandler::addLin_(LogCons &cd, RelaxationPtr rel)
{
  double a = cd.riv->getLb();
  double b = cd.riv->getUb();
  double pts[3] = {a, b, 0.5 * (a + b)};
  int n = 1;                       // fixed variable

  if (b - a > 1e-5) {
    // third point: intersection of the tangents at a and b, kept 5% inside
    double xi  = a * b * std::log1p((b - a) / a) / (b - a);
    double gap = 0.05 * (b - a);
    pts[2] = std::min(std::max(xi, a + gap), b - gap);
    n = 3;
  }

  for (int i = 0; i < n; ++i) {
    // cd.linCons.push_back(addTangent_(cd.riv, cd.rov, pts[i], rel));
    addTangent_(cd.riv, cd.rov, pts[i], rel);
  }
}

void LogHandler::addCut_(VariablePtr x, VariablePtr y, double xval,
                         double yval, RelaxationPtr rel, bool &ifcuts)
{
  ifcuts = (yval - std::log(xval) > aTol_);
  if (ifcuts) {
    addTangent_(x, y, xval, rel);
#if SPEW
    log_->msgStream(LogDebug1) << me_ << "Separation cut added for violation "
                               << yval - std::log(xval) << " (Threshold was "
                               << aTol_ << ")" << std::endl;
#endif
  }
}


void LogHandler::addSecant_(LogCons &cd, RelaxationPtr rel)
{
  double rlb = cd.riv->getLb(), rub = cd.riv->getUb();
  // skip only if each bound is unchanged, or tightened by at most bTol_
  if (cd.secCon &&
      (rlb == cd.lastLb || (rlb > cd.lastLb && rlb - cd.lastLb <= bTol_)) &&
      (rub == cd.lastUb || (rub < cd.lastUb && cd.lastUb - rub <= bTol_))) {
    return;
  }
  cd.lastLb = rlb;
  cd.lastUb = rub;
 
  // addDefaultLogBounds_ guarantees LBd_ <= rlb and rub <= UBd_
  assert(rlb > 0.0);
  double fxlb = std::log(rlb);
 
  // slope 0 ( y >= log(rlb)) 
  double m = 0.0;
  if (rub < UBd_ && std::log(rub / rlb) > vTol_) {
    m = (std::log(rub) - fxlb) / (rub - rlb);
  }
 
  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  if (m != 0.0) {
    lf->addTerm(cd.riv, -m);
  }
  double lb = fxlb - m * rlb;
 
  if (cd.secCon) {
    rel->changeConstraint(cd.secCon, lf, lb, INFINITY);
  } else {
    cd.secCon = rel->newConstraint((FunctionPtr) new Function(lf), lb, INFINITY);
  }
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "secant for " << cd.rov->getName()
                             << " = log(" << cd.riv->getName() << ") on ["
                             << rlb << ", " << rub << "]: ";
  cd.secCon->write(log_->msgStream(LogDebug1));
  log_->msgStream(LogDebug1) << std::endl;
#endif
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


bool LogHandler::isFeasible_(ConstSolutionPtr sol, RelaxationPtr, bool &,
                             double &inf_meas)
{
  const double *primal = sol->getPrimal();
  DoubleVector x(primal, primal + p_->getNumVars());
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
                          ModVector &, bool *sol_found, SeparationStatus *)
{
  double xval, yval;
  double stime = timer_->query();
  const double *x = sol->getPrimal();
  ++sStats_.iters;
  *sol_found = false;
  
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    LogCons *cd = *it;
    xval = x[cd->riv->getIndex()];
    yval = x[cd->rov->getIndex()];
    bool added = false;

    if (xval <= LBd_) {
      continue;
    }
    addCut_(cd->riv, cd->rov, xval, yval, rel, added);
    if (added) {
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
  double len = ub - lb;
  double value = xval;

  if (value < lb + minFromBds * len) {
    value = lb + minFromBds * len;
  } else if (value > ub - minFromBds * len) {
    value = ub - minFromBds * len;
  }
  if (!(value > v->getLb() + 1e-8 && value < v->getUb() - 1e-8)) {
    std::cerr <<me_<< "Warning!  Branching on variable with bounds/value: ["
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

bool LogHandler::propLogBnds_(LogConsPtr cdata, bool *changed)
{
  VariablePtr x = (VariablePtr) cdata->iv;   // input variable x
  VariablePtr y = (VariablePtr) cdata->ov;   // output variable y = log(x)
  double xlb = x->getLb();
  double xub = x->getUb();
  double new_ylb, new_yub, new_xlb, new_xub;

  // Infeasibility check: log(x) is undefined for x <= 0
  if (xub <= 0.0) {
    return true;
  }

  // x -> y
  if (xlb > 0.0) {
    new_ylb = std::log(xlb);
  } else {
    // x may approach 0: y is bounded below only through the domain guard
    new_ylb = std::log(LBd_);
  }
  new_yub = (xub < INFINITY) ? std::log(xub) : INFINITY;

  if (updatePBnds_(y, new_ylb, new_yub, changed) < 0) {
    return true;
  }

  // y -> x: the inverse of y = log(x) is x = e^y, which maps (-inf, inf)
  // to (0, inf). y bounds are re-read: they may just have been tightened.
  double ylb = y->getLb();
  double yub = y->getUb();

  new_xlb = (ylb > LBd_) ? std::exp(ylb) : 0.0;     // e^(-inf) -> 0
  new_xub = (yub < UBd_) ? std::exp(yub) : INFINITY; // overflow protection

  return updatePBnds_(x, new_xlb, new_xub, changed) < 0;
}

int LogHandler::updatePBnds_(VariablePtr p,
                             double newlb,
                             double newub,
                             bool *changed)
{
  double lb = p->getLb();
  double ub = p->getUb();

#if SPEW
  if (newlb > lb + bTol_ || newub < ub - bTol_) {
    log_->msgStream(LogDebug2) << me_ << "Tightening bounds for: "
                               << p->getName() << " (Index: " << p->getIndex()
                               << ")" << std::endl;
  }
#endif

  if (p->getType() == Binary || p->getType() == ImplBin ||
      p->getType() == Integer || p->getType() == ImplInt) {
    // snap values within 1e-4 of a whole number
    if (std::fabs(newlb - std::round(newlb)) < bTol_) {
      newlb = std::round(newlb);
    }
    if (std::fabs(newub - std::round(newub)) < bTol_) {
      newub = std::round(newub);
    }
    // lower bound: ceil unless newlb is within bTol_ above an integer
    if (newlb - std::floor(newlb) < bTol_) {
      newlb = std::floor(newlb);
    } else {
      newlb = std::ceil(newlb);
    }
    // upper bound: floor unless newub is withineTol_ below an integer
    if (std::ceil(newub) - newub < bTol_) {
      newub = std::ceil(newub);
    } else {
      newub = std::floor(newub);
    }
  }

  // tighten bounds if possible (counted once per variable)
  bool tightened = false;
  if (newlb > lb) {
    lb = newlb;
    tightened = true;
  }
  if (newub < ub) {
    ub = newub;
    tightened = true;
  }
  if (tightened) {
    *changed = true;
    ++pStats_.vBnd;
  }

  // infeasibility check
  if (lb > ub + bTol_) {
#if SPEW
    log_->msgStream(LogDebug2) << me_ << "Infeasible bounds for variable "
                               << p->getName() << ": [" << lb << ", " << ub
                               << "]" << std::endl;
#endif
    return -1;
  }

  // treat nearly-equal bounds as fixed
  if (std::fabs(ub - lb) <= vTol_) {
    double mid = 0.5 * (lb + ub);
    lb = mid;
    ub = mid;
  }

  // apply changes
  if (*changed) {
    p->setLb_(lb);
    p->setUb_(ub);
  }
  return 0;
}

bool LogHandler::addDefaultLogBounds_(LogConsPtr cd, bool *changed)
{
  VariablePtr x = (VariablePtr) cd->iv;
 
  if (x->getLb() < LBd_) {
    if (updatePBnds_(x, LBd_, x->getUb(), changed) < 0) {
      return true;
    }
    ++bStats_.dlb;
  }
  if (x->getUb() > UBd_) {
    if (updatePBnds_(x, x->getLb(), UBd_, changed) < 0) {
      return true;
    }
    ++bStats_.dub;
  }
  return false;
}



bool LogHandler::varBndsFromCons_(bool *changed)
{
  for (LogConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (addDefaultLogBounds_(*it, changed) || propLogBnds_(*it, changed)) {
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

bool LogHandler::presolveNode(RelaxationPtr,
                              NodePtr,
                              SolutionPoolPtr,
                              ModVector &,
                              ModVector &)
{
  return false;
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
      << me_ << "Variables given default lb      = " << bStats_.dlb << std::endl
      << me_ << "Variables given default ub      = " << bStats_.dub << std::endl;
 
  out << me_ << "Statistics for relaxation by LogHandler:" << std::endl
      << me_ << "Time taken in relaxation        = " << relTime_ << std::endl;
  
  out << me_ << "Statistics for separation by LogHandler:" << std::endl
      << me_ << "Number of calls to separate     = " << sStats_.iters << std::endl
      << me_ << "Number of tangent cuts added    = " << sStats_.tangentcuts << std::endl
      << me_ << "Time taken in separation        = " << sStats_.time << std::endl;
  out.precision(p);
}
 
