import { useEffect, useState } from 'react';

import { api, ApiError, clearToken, getToken } from '@/api/client';
import { Dashboard } from '@/components/Dashboard';
import { LoginForm } from '@/components/LoginForm';
import { ProfilePage } from '@/components/ProfilePage';
import { RegisterForm } from '@/components/RegisterForm';
import type { User } from '@/types';
import { suppressKeyRepeatActivation } from '@/utils/keyRepeat';

export function App() {
  const [user, setUser] = useState<User | null>(null);
  const [checking, setChecking] = useState(getToken() !== null);
  const [error, setError] = useState<string | null>(null);
  const [attempt, setAttempt] = useState(0);
  const [signingOut, setSigningOut] = useState(false);
  const [registering, setRegistering] = useState(false);
  const [profileOpen, setProfileOpen] = useState(false);

  // A held Enter must not re-click whatever button has focus.
  useEffect(() => suppressKeyRepeatActivation(), []);

  useEffect(() => {
    let cancelled = false;
    const onUnauthorized = (): void => {
      cancelled = true;
      setUser(null);
      setChecking(false);
      setError(null);
    };
    window.addEventListener('homestr:unauthorized', onUnauthorized);
    if (getToken() !== null) {
      api
        .me()
        .then((currentUser) => {
          if (!cancelled) {
            setUser(currentUser);
            setChecking(false);
          }
        })
        .catch((cause: unknown) => {
          if (cancelled) {
            return;
          }
          setChecking(false);
          if (cause instanceof ApiError && cause.status === 401) {
            clearToken();
            setUser(null);
          } else {
            setError('Could not verify your session. Check your connection and retry.');
          }
        });
    }
    return () => {
      cancelled = true;
      window.removeEventListener('homestr:unauthorized', onUnauthorized);
    };
  }, [attempt]);

  const handleAuthenticated = (authenticated: User): void => {
    setUser(authenticated);
    setRegistering(false);
    setProfileOpen(false);
  };

  const signOut = async (): Promise<void> => {
    setSigningOut(true);
    setError(null);
    try {
      await api.logout();
      setUser(null);
    } catch (cause) {
      if (!(cause instanceof ApiError && cause.status === 401)) {
        setError('Could not sign out. Please retry.');
      }
    } finally {
      setSigningOut(false);
    }
  };

  if (checking) {
    return <p role="status">Checking your session…</p>;
  }

  if (user === null) {
    if (error !== null) {
      return (
        <main>
          <p role="alert">{error}</p>
          <button
            type="button"
            onClick={() => {
              setError(null);
              setChecking(true);
              setAttempt((current) => current + 1);
            }}
          >
            Retry
          </button>
        </main>
      );
    }
    return registering ? (
      <RegisterForm
        onAuthenticated={handleAuthenticated}
        onShowLogin={() => setRegistering(false)}
      />
    ) : (
      <LoginForm
        onAuthenticated={handleAuthenticated}
        onShowRegister={() => setRegistering(true)}
      />
    );
  }

  return (
    <>
      <header className="app-header">
        <div className="app-bar">
          <strong className="brand">
            <span className="brand__mark" aria-hidden="true" />
            HomeStr
          </strong>
          <div className="app-bar__account">
            <span>{user.email}</span>
            <nav aria-label="Account">
              <button type="button" onClick={() => setProfileOpen((open) => !open)}>
                {profileOpen ? 'Dashboard' : 'Profile'}
              </button>
            </nav>
            <button type="button" disabled={signingOut} onClick={() => void signOut()}>
              {signingOut ? 'Signing out…' : 'Sign out'}
            </button>
          </div>
        </div>
      </header>
      {error !== null && <p role="alert">{error}</p>}
      {profileOpen ? <ProfilePage user={user} onUserChange={setUser} /> : <Dashboard user={user} />}
    </>
  );
}
