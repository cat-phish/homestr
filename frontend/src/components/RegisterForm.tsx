import { useState } from 'react';

import { api, ApiError } from '@/api/client';
import type { User } from '@/types';

const MIN_PASSWORD_LENGTH = 8;

interface RegisterFormProps {
  onAuthenticated: (user: User) => void;
  onShowLogin: () => void;
}

export function RegisterForm({ onAuthenticated, onShowLogin }: RegisterFormProps) {
  const [name, setName] = useState('');
  const [email, setEmail] = useState('');
  const [password, setPassword] = useState('');
  const [confirmation, setConfirmation] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [pending, setPending] = useState(false);

  const handleSubmit = async (event: React.FormEvent<HTMLFormElement>): Promise<void> => {
    event.preventDefault();
    if (password.length < MIN_PASSWORD_LENGTH) {
      setError(`Use a password of at least ${MIN_PASSWORD_LENGTH} characters`);
      return;
    }
    if (password !== confirmation) {
      setError('The passwords do not match');
      return;
    }
    setPending(true);
    setError(null);
    try {
      const { user } = await api.register(name, email, password);
      onAuthenticated(user);
    } catch (cause) {
      setError(cause instanceof ApiError ? cause.message : 'Could not reach the hub');
    } finally {
      setPending(false);
    }
  };

  return (
    <form className="login" onSubmit={(event) => void handleSubmit(event)}>
      <h1>Create an account</h1>

      <label htmlFor="register-name">Name</label>
      <input
        id="register-name"
        name="name"
        type="text"
        autoComplete="name"
        maxLength={100}
        required
        value={name}
        onChange={(event) => setName(event.target.value)}
      />

      <label htmlFor="register-email">Email</label>
      <input
        id="register-email"
        name="email"
        type="email"
        autoComplete="username"
        maxLength={255}
        required
        value={email}
        onChange={(event) => setEmail(event.target.value)}
      />

      <label htmlFor="register-password">Password</label>
      <input
        id="register-password"
        name="password"
        type="password"
        autoComplete="new-password"
        minLength={MIN_PASSWORD_LENGTH}
        required
        value={password}
        onChange={(event) => setPassword(event.target.value)}
      />

      <label htmlFor="register-confirmation">Confirm password</label>
      <input
        id="register-confirmation"
        name="confirmation"
        type="password"
        autoComplete="new-password"
        required
        value={confirmation}
        onChange={(event) => setConfirmation(event.target.value)}
      />

      {error !== null && <p role="alert">{error}</p>}

      <button type="submit" disabled={pending}>
        {pending ? 'Creating account…' : 'Create account'}
      </button>
      <button type="button" disabled={pending} onClick={onShowLogin}>
        Back to sign in
      </button>
    </form>
  );
}
