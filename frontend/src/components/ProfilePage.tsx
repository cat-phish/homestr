import { useState } from 'react';

import { api, ApiError } from '@/api/client';
import type { User } from '@/types';

const MIN_PASSWORD_LENGTH = 8;

interface ProfilePageProps {
  user: User;
  onUserChange: (user: User) => void;
}

const errorMessage = (cause: unknown): string =>
  cause instanceof ApiError ? cause.message : 'Could not reach the hub';

function DetailsForm({ user, onUserChange }: ProfilePageProps) {
  const [name, setName] = useState(user.name);
  const [email, setEmail] = useState(user.email);
  const [currentPassword, setCurrentPassword] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [saved, setSaved] = useState(false);
  const [pending, setPending] = useState(false);

  const isAdmin = user.role === 'admin';
  const emailChanged = email.trim().toLowerCase() !== user.email;

  const handleSubmit = async (event: React.FormEvent<HTMLFormElement>): Promise<void> => {
    event.preventDefault();
    setPending(true);
    setError(null);
    setSaved(false);
    try {
      const updated = await api.updateProfile({
        name,
        ...(emailChanged ? { email, currentPassword } : {}),
      });
      onUserChange(updated);
      setName(updated.name);
      setEmail(updated.email);
      setCurrentPassword('');
      setSaved(true);
    } catch (cause) {
      setError(errorMessage(cause));
    } finally {
      setPending(false);
    }
  };

  return (
    <form className="profile__section" onSubmit={(event) => void handleSubmit(event)}>
      <h2>Your details</h2>

      <label htmlFor="profile-name">Name</label>
      <input
        id="profile-name"
        type="text"
        autoComplete="name"
        maxLength={100}
        required
        value={name}
        onChange={(event) => setName(event.target.value)}
      />

      <label htmlFor="profile-email">Email</label>
      <input
        id="profile-email"
        type="email"
        autoComplete="username"
        maxLength={255}
        required
        disabled={isAdmin}
        value={email}
        onChange={(event) => setEmail(event.target.value)}
      />
      {isAdmin && <p>The administrator email cannot be changed.</p>}

      {emailChanged && (
        <>
          <label htmlFor="profile-email-password">Current password (needed to change email)</label>
          <input
            id="profile-email-password"
            type="password"
            autoComplete="current-password"
            required
            value={currentPassword}
            onChange={(event) => setCurrentPassword(event.target.value)}
          />
        </>
      )}

      {error !== null && <p role="alert">{error}</p>}
      {saved && <p role="status">Profile saved</p>}

      <button type="submit" disabled={pending}>
        {pending ? 'Saving…' : 'Save details'}
      </button>
    </form>
  );
}

function PasswordForm() {
  const [currentPassword, setCurrentPassword] = useState('');
  const [newPassword, setNewPassword] = useState('');
  const [confirmation, setConfirmation] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [saved, setSaved] = useState(false);
  const [pending, setPending] = useState(false);

  const handleSubmit = async (event: React.FormEvent<HTMLFormElement>): Promise<void> => {
    event.preventDefault();
    setSaved(false);
    if (newPassword.length < MIN_PASSWORD_LENGTH) {
      setError(`Use a password of at least ${MIN_PASSWORD_LENGTH} characters`);
      return;
    }
    if (newPassword !== confirmation) {
      setError('The new passwords do not match');
      return;
    }
    setPending(true);
    setError(null);
    try {
      await api.updateProfile({ newPassword, currentPassword });
      setCurrentPassword('');
      setNewPassword('');
      setConfirmation('');
      setSaved(true);
    } catch (cause) {
      setError(errorMessage(cause));
    } finally {
      setPending(false);
    }
  };

  return (
    <form className="profile__section" onSubmit={(event) => void handleSubmit(event)}>
      <h2>Change password</h2>
      <p>Other devices signed in to this account will be signed out.</p>

      <label htmlFor="profile-current-password">Current password</label>
      <input
        id="profile-current-password"
        type="password"
        autoComplete="current-password"
        required
        value={currentPassword}
        onChange={(event) => setCurrentPassword(event.target.value)}
      />

      <label htmlFor="profile-new-password">New password</label>
      <input
        id="profile-new-password"
        type="password"
        autoComplete="new-password"
        minLength={MIN_PASSWORD_LENGTH}
        required
        value={newPassword}
        onChange={(event) => setNewPassword(event.target.value)}
      />

      <label htmlFor="profile-confirm-password">Confirm new password</label>
      <input
        id="profile-confirm-password"
        type="password"
        autoComplete="new-password"
        required
        value={confirmation}
        onChange={(event) => setConfirmation(event.target.value)}
      />

      {error !== null && <p role="alert">{error}</p>}
      {saved && <p role="status">Password changed</p>}

      <button type="submit" disabled={pending}>
        {pending ? 'Saving…' : 'Change password'}
      </button>
    </form>
  );
}

function DeleteAccount({ user }: { user: User }) {
  const [confirming, setConfirming] = useState(false);
  const [password, setPassword] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [pending, setPending] = useState(false);

  if (user.role === 'admin') {
    return (
      <section className="profile__section">
        <h2>Delete account</h2>
        <p>The administrator account cannot be deleted.</p>
      </section>
    );
  }

  const handleSubmit = async (event: React.FormEvent<HTMLFormElement>): Promise<void> => {
    event.preventDefault();
    setPending(true);
    setError(null);
    try {
      // Success ends the session, which returns the app to the sign-in screen.
      await api.deleteAccount(password);
    } catch (cause) {
      setError(errorMessage(cause));
      setPending(false);
    }
  };

  return (
    <form
      className="profile__section profile__danger"
      onSubmit={(event) => void handleSubmit(event)}
    >
      <h2>Delete account</h2>
      <p>
        This permanently deletes your account. The household&rsquo;s devices and routines are not
        affected.
      </p>

      {confirming ? (
        <>
          <label htmlFor="profile-delete-password">Confirm with your password</label>
          <input
            id="profile-delete-password"
            type="password"
            autoComplete="current-password"
            required
            value={password}
            onChange={(event) => setPassword(event.target.value)}
          />
          {error !== null && <p role="alert">{error}</p>}
          <button type="submit" disabled={pending}>
            {pending ? 'Deleting…' : 'Permanently delete my account'}
          </button>
          <button
            type="button"
            disabled={pending}
            onClick={() => {
              setConfirming(false);
              setPassword('');
              setError(null);
            }}
          >
            Cancel
          </button>
        </>
      ) : (
        <button type="button" onClick={() => setConfirming(true)}>
          Delete account
        </button>
      )}
    </form>
  );
}

export function ProfilePage({ user, onUserChange }: ProfilePageProps) {
  return (
    <main className="profile">
      <h1>Profile</h1>
      <DetailsForm user={user} onUserChange={onUserChange} />
      <PasswordForm />
      <DeleteAccount user={user} />
    </main>
  );
}
